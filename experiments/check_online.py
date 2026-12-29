"""Black-box test: send each job only after seeing a live event from the previous one."""
import argparse
import os
from pathlib import Path
from queue import Queue, Empty
import subprocess
import threading
import time


def verify(command, cwd, env, prompts):
    stream = Queue()
    with subprocess.Popen(command, cwd=cwd, env=env, stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, encoding="utf-8", errors="replace",
                          creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)) as proc:
        def read():
            for line in proc.stdout:
                stream.put(line.rstrip())
            stream.put(None)

        reader = threading.Thread(target=read, daemon=True)
        reader.start()
        events = []

        def send(line):
            proc.stdin.write(line + "\n")
            proc.stdin.flush()

        def until(prefix):
            while True:
                try:
                    line = stream.get(timeout=60)
                except Empty as e:
                    raise TimeoutError("timed out waiting for " + prefix) from e
                if line is None:
                    raise RuntimeError("early exit waiting for " + prefix)
                print(line, flush=True)
                events.append(line)
                if line.startswith("rejected"):
                    raise RuntimeError(line)
                if line.startswith(prefix):
                    return

        try:
            until("ready ")
            send(prompts[0])
            until("first id=1 ")
            send(prompts[1])
            until("done id=1 ")
            if not any(x.startswith("done id=2 ") for x in events):
                raise AssertionError("second request did not finish during first generation")
            time.sleep(0.1)
            send(prompts[2])
            until("done id=3 ")
            send(prompts[3])
            send("quit")
            until("closed")
            assert proc.wait(timeout=15) == 0
            reader.join(timeout=5)
            for i in range(1, 5):
                for kind in ("accepted", "admit", "first", "done"):
                    assert sum((x+" ").startswith(f"{kind} id={i} ") for x in events) == 1
            if "online" in command:
                assert all('text="' in x for x in events if x.startswith("done "))
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
    print("PASS: mid-generation submit, idle wake, slot reuse, drain, exactly one completion per ID")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, default=Path("build/llm_sim.exe"))
    parser.add_argument("--runtime", type=Path)
    parser.add_argument("--model", type=Path)
    parser.add_argument("--gpu", default="Vulkan1")
    args = parser.parse_args()
    env = os.environ.copy()
    exe = str(args.exe.resolve())
    if args.runtime and args.model:
        runtime = args.runtime.resolve()
        env["PATH"] = str(runtime) + os.pathsep + env["PATH"]
        env["GGML_BACKEND_PATH"] = str(runtime / "ggml-vulkan.dll")
        verify([exe, "online", str(args.model.resolve()), args.gpu], runtime, env, [
            "192 Write a very long fairy tale about a lost dog. Include many details.",
            "8 What is 2+2? Answer with a number.",
            "16 What is the capital of Italy? One word.",
            "12 Name one color."])
    elif not args.runtime and not args.model:
        verify([exe, "--online", "--batch", "2"], None, env, ["8 96", "3 2", "4 3", "1 1"])
    else:
        parser.error("--runtime and --model must be supplied together")
