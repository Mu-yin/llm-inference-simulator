"""Compare complete CSV reports from the virtual engine, live stdin and an optional earlier binary."""
import argparse
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory


ROOT = Path(__file__).resolve().parents[1]
REPORTS = ('summary', 'requests', 'lengths', 'gaps', 'diagnostics', 'events', 'steps', 'decisions')


def collect(exe, flags, target, stdin=None):
    result = subprocess.run([exe, *flags, '--quiet-trace', '--out', target], input=stdin,
                            capture_output=True, text=True, timeout=15, check=True)
    if 'rejected ' in result.stdout:
        raise RuntimeError(result.stdout)
    return {key: (target / (key + '.csv')).read_bytes() for key in REPORTS}


def compare(expected, actual, label):
    different = [k for k in REPORTS if expected[k] != actual[k]]
    if different:
        raise RuntimeError(f'{label} differs in {different}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--exe', type=Path, default=ROOT / 'build/llm_sim.exe')
    parser.add_argument('--reference', type=Path, help='previous executable for cross-version comparison')
    args = parser.parse_args()
    exe = args.exe.resolve()
    # The second request arrives one virtual day later, the next three arrive
    # during generation. A request at exactly the horizon is still admissible.
    jobs = ['100 4 6 8', '86400000000 1 2 8', '400 2 2 8', '400 1 1 8', '1000 4 3 8']
    stream = '\n'.join([jobs[0], 'advance 400', *jobs[1:4], 'advance 1000', jobs[4], 'quit', ''])
    count = 0
    with TemporaryDirectory() as temp:
        root = Path(temp)
        script = root / 'jobs.csv'
        script.write_text('\n'.join(x.replace(' ', ',') for x in jobs) + '\n', encoding='utf-8')
        for policy in ('fcfs', 'static', 'continuous'):
            for profile in ([], ['--timing-profile', ROOT / 'results/final/calibration/coefficients.txt']):
                for rule in ('fifo', 'backfill', 'qubo'):
                    flags = ['--policy', policy, '--batch', '3', '--prefill-chunk', '2',
                             '--kv', '16', '--step-tokens', '6', '--admission', rule, *profile]
                    scripted = [*flags, '--workload', script]
                    expected = collect(exe, scripted, root / f'expected-{count}')
                    for repeat in range(2):
                        live = collect(exe, [*flags, '--online', '--clock', 'virtual'],
                                       root / f'live-{count}-{repeat}', stream)
                        compare(expected, live, (policy, profile, rule, repeat))
                    if args.reference and rule != 'qubo':
                        previous = collect(args.reference.resolve(), scripted, root / f'previous-{count}')
                        compare(expected, previous, ('previous', policy, profile, rule))
                    count += 1
    print(f'PASS: {count} virtual experiments, two live replays each, {len(REPORTS)} CSVs per run')


if __name__ == '__main__':
    main()
