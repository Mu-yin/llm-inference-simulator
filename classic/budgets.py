"""Reproduce the long-prompt experiment without overwriting user reports."""
import csv
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parent
exe = root / 'sim.exe'
if not exe.exists():
    exe = root / 'sim'

def measure(folder, budget):
    subprocess.run([exe, root/'long.txt', '2', '1024', str(budget)],
                   cwd=folder, stdout=subprocess.DEVNULL, check=True)
    def rows(name):
        with open(Path(folder)/('chunk_'+name+'.csv')) as f:
            return [r for r in csv.DictReader(f) if r['policy']=='FIFO']
    a, b, c = rows('requests')
    summary, = rows('summary')
    trace = rows('trace')
    assert int(summary['tokens']) == 7
    assert sum(round((float(r['prefill_ms'])-.3)*40) for r in trace
               if float(r['prefill_ms'])) == 516
    for r in trace:
        assert float(r['prefill_ms']) <= .30001 + .025*budget
        assert int(r['KV_used']) <= int(r['reserved_before']) <= 1024
    assert int(trace[-1]['reserved_after']) == 0
    if budget >= 4:
        assert float(b['finish']) == 1.642
    if budget == 64:
        assert float(a['finish']) == 10.708 and float(c['finish']) == 22.9605
        assert sum(float(r['decode_ms'])==0 for r in trace) == 4
    return [budget,a['finish'],c['first'],c['finish'],summary['mean_ms'],summary['tok_s']]

with tempfile.TemporaryDirectory() as temp:
    results = [measure(temp,b) for b in (512,256,128,64,32,1)]
    assert results[0][1:] == measure(temp,1024)[1:]
with open(root/'budgets.csv','w',newline='') as f:
    out = csv.writer(f)
    out.writerow(['budget','A_finish','C_first','C_finish','mean_ms','tok_s'])
    out.writerows(results)
print('Budget checks passed')
