"""Local HTTP adapter for one persistent C++ online engine. Python standard library only."""
import argparse
from collections import deque
from concurrent.futures import Future
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import subprocess
import threading

ROOT = Path(__file__).resolve().parents[1]


def request_line(body, native):
    def length(name):
        value = body.get(name)
        if type(value) is not int or not 1 <= value <= 1_000_000:
            raise ValueError(f"invalid {name}")
        return value

    if not isinstance(body, dict):
        raise ValueError("expected a JSON object")
    if not native:
        return f"{length('input_tokens')} {length('output_tokens')}"
    prompt = body.get("prompt")
    if not isinstance(prompt, str) or not prompt.strip() or any(c in prompt for c in "\r\n\0"):
        raise ValueError("expected a nonempty single-line prompt")
    return f"{length('max_tokens')} {prompt}"


class EngineProcess:
    def __init__(self, exe, runtime=None, model=None, gpu="Vulkan1"):
        self.native = model is not None
        env = os.environ.copy()
        if self.native:
            runtime = runtime.resolve()
            env["PATH"] = str(runtime) + os.pathsep + env["PATH"]
            env["GGML_BACKEND_PATH"] = str(runtime / "ggml-vulkan.dll")
            args = ["online", str(model.resolve()), gpu]
        else:
            args = ["--online"]
        self.lock = threading.Lock()
        self.writer = threading.Lock()
        self.pending = deque()
        self.running = {}
        self.closed = False
        self.proc = subprocess.Popen([str(exe.resolve()), *args], cwd=runtime, env=env,
                                     stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                     encoding="utf-8", errors="replace",
                                     creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        if not self.proc.stdout.readline().startswith("ready "):
            self.proc.kill()
            self.proc.wait()
            raise RuntimeError("C++ engine failed to start")
        self.reader = threading.Thread(target=self.read_events)
        self.reader.start()

    def submit(self, body):
        line = request_line(body, self.native)
        future = Future()
        # Never hold the event reader's lock across blocking pipe I/O.
        with self.writer:
            with self.lock:
                if self.closed:
                    raise RuntimeError("worker unavailable")
                if len(self.pending) + len(self.running) >= 256:
                    raise RuntimeError("service full")
                self.pending.append(future)
            self.proc.stdin.write(line + "\n")
            self.proc.stdin.flush()
        return future

    def read_events(self):
        try:
            for line in self.proc.stdout:
                if line.strip() == "closed":
                    break
                with self.lock:
                    if line.startswith("rejected "):
                        reason = line[9:].strip()
                        error = RuntimeError if reason == "service full" else ValueError
                        self.pending.popleft().set_exception(error(reason))
                        continue
                    header, _, text = line.partition(" text=")
                    kind, *fields = header.split()
                    data = {k: int(v) for k, v in (field.split("=", 1) for field in fields)}
                    key = data["id"]
                    if kind == "accepted":
                        self.running[key] = (self.pending.popleft(), {"id": key})
                        continue
                    future, reply = self.running[key]
                    if kind == "admit":
                        reply["queue_us"] = data["elapsed_us"]
                    elif kind == "first":
                        reply["ttft_us"] = data["elapsed_us"]
                    elif kind == "done":
                        reply.update(latency_us=data["elapsed_us"], output_tokens=data["tokens"])
                        if self.native:
                            reply["text"] = json.loads(text, strict=False) if text else ""
                        del self.running[key]
                        future.set_result(reply)
        finally:
            with self.lock:
                self.closed = True
                for f in [*self.pending, *(f for f, _ in self.running.values())]:
                    f.set_exception(RuntimeError("engine stopped before completion"))

    def close(self):
        with self.writer:
            with self.lock:
                self.closed = True
            try:
                self.proc.stdin.close()  # EOF drains all accepted requests.
            except BrokenPipeError:
                pass
        self.reader.join()
        if self.proc.wait() != 0:
            raise RuntimeError("C++ engine failed")


class LocalServer(ThreadingHTTPServer):
    daemon_threads = False  # Finish sending replies during graceful shutdown.


class Handler(BaseHTTPRequestHandler):
    def setup(self):
        super().setup()
        self.connection.settimeout(15)

    def reply(self, status, data):
        raw = json.dumps(data, ensure_ascii=False).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)

    def do_POST(self):
        if self.path != "/generate":
            return self.reply(404, {"error": "use POST /generate"})
        if self.headers.get_content_type() != "application/json":
            return self.reply(415, {"error": "expected application/json"})
        try:
            size = int(self.headers.get("Content-Length", "0"))
            if not 0 < size <= 131072:
                raise ValueError("invalid body length")
            body = json.loads(self.rfile.read(size))
            answer = self.server.engine.submit(body).result(timeout=300)
        except TimeoutError:
            return self.reply(504, {"error": "request timed out; running jobs are not cancelled"})
        except (ValueError, RecursionError) as error:
            return self.reply(400, {"error": str(error)})
        except (RuntimeError, OSError) as error:
            return self.reply(503, {"error": str(error)})
        self.reply(200, answer)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=8765)
    parser.add_argument("--exe", type=Path)
    parser.add_argument("--runtime", type=Path)
    parser.add_argument("--model", type=Path)
    parser.add_argument("--gpu", default="Vulkan1")
    args = parser.parse_args()
    if bool(args.model) != bool(args.runtime):
        parser.error("set --model and --runtime together")
    exe = args.exe or ROOT / ("build/online-qwen/llama_native.exe" if args.model else "bin/llm_sim.exe")
    with LocalServer(("127.0.0.1", args.port), Handler) as server:
        server.engine = EngineProcess(exe, args.runtime, args.model, args.gpu)
        print(f"POST http://127.0.0.1:{server.server_port}/generate", flush=True)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass
        finally:
            server.engine.close()


if __name__ == "__main__":
    main()
