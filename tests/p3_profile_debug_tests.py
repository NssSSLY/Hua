import json
import subprocess
import sys
import tempfile
from pathlib import Path

HUA = Path(sys.argv[1]).resolve()


def send_dap(proc, seq, command, arguments=None):
    msg = {"seq": seq, "type": "request", "command": command}
    if arguments is not None:
        msg["arguments"] = arguments
    raw = json.dumps(msg).encode("utf-8")
    proc.stdin.write(f"Content-Length: {len(raw)}\r\n\r\n".encode("ascii") + raw)
    proc.stdin.flush()


def read_dap(proc):
    length = 0
    while True:
        line = proc.stdout.readline()
        if not line:
            return None
        s = line.decode("ascii").strip()
        if not s:
            break
        if s.lower().startswith("content-length:"):
            length = int(s.split(":", 1)[1].strip())
    body = proc.stdout.read(length)
    return json.loads(body.decode("utf-8"))


def test_profile_cpu(root: Path):
    src = root / "prof.hua"
    src.write_text(
        "fn leaf(x int) int { return x * 3 + 1 }\n"
        "fn work(n int) int {\n"
        "    var s = 0\n"
        "    for i in 0..n { s = s + leaf(i) }\n"
        "    return s\n"
        "}\n"
        "fn main() { print(work(50)) }\n",
        encoding="utf-8",
    )
    p = subprocess.run([str(HUA), "run", str(src), "--profile-cpu"], capture_output=True, text=True, timeout=20)
    assert p.returncode == 0, p.stderr
    assert p.stdout.strip() == "3725", p.stdout
    prof_lines = [l for l in p.stderr.splitlines() if '"hua.profile.cpu.v1"' in l]
    assert len(prof_lines) == 1, p.stderr
    data = json.loads(prof_lines[0])
    by_name = {f["name"]: f for f in data["functions"]}
    assert by_name["leaf"]["calls"] == 50, by_name
    assert by_name["work"]["calls"] == 1, by_name
    assert by_name["main"]["calls"] == 1, by_name
    print("PASS --profile-cpu (hua.profile.cpu.v1)")


def test_dap_debugger(root: Path):
    src = root / "dbg.hua"
    src.write_text(
        "fn add(a int, b int) int {\n"
        "    return a + b\n"
        "}\n"
        "fn main() {\n"
        "    print(add(19, 23))\n"
        "}\n",
        encoding="utf-8",
    )
    proc = subprocess.Popen([str(HUA), "debug"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    try:
        seq = 1
        send_dap(proc, seq, "initialize", {"adapterID": "hua"}); seq += 1
        r_init = read_dap(proc)
        ev_init = read_dap(proc)
        assert r_init["success"] and ev_init["event"] == "initialized", (r_init, ev_init)

        send_dap(proc, seq, "setBreakpoints", {
            "source": {"path": str(src)},
            "breakpoints": [{"line": 1}],
        }); seq += 1
        r_bp = read_dap(proc)
        assert r_bp["success"] and r_bp["body"]["breakpoints"][0]["verified"], r_bp

        send_dap(proc, seq, "launch", {"program": str(src)}); seq += 1
        assert read_dap(proc)["success"]

        send_dap(proc, seq, "configurationDone"); seq += 1
        assert read_dap(proc)["success"]

        # Expect stopped at breakpoint on fn add (line 1)
        ev_stop = read_dap(proc)
        assert ev_stop["event"] == "stopped" and ev_stop["body"]["reason"] == "breakpoint", ev_stop

        send_dap(proc, seq, "stackTrace", {"threadId": 1}); seq += 1
        r_st = read_dap(proc)
        frames = r_st["body"]["stackFrames"]
        assert frames[0]["name"] == "add" and frames[1]["name"] == "main", frames

        send_dap(proc, seq, "variables", {"variablesReference": frames[0]["id"]}); seq += 1
        r_vars = read_dap(proc)
        vmap = {v["name"]: v["value"] for v in r_vars["body"]["variables"]}
        assert vmap == {"a": "19", "b": "23"}, vmap

        send_dap(proc, seq, "continue", {"threadId": 1}); seq += 1
        assert read_dap(proc)["success"]

        events = []
        for _ in range(5):
            ev = read_dap(proc)
            if not ev:
                break
            events.append(ev)
            if ev.get("event") == "terminated":
                break
        stdout_ev = [e for e in events if e.get("event") == "output" and e["body"]["category"] == "stdout"]
        assert stdout_ev and stdout_ev[0]["body"]["output"] == "42\n", events
        assert any(e.get("event") == "exited" and e["body"]["exitCode"] == 0 for e in events), events

        send_dap(proc, seq, "disconnect"); seq += 1
        assert read_dap(proc)["success"]
        proc.wait(timeout=5)
        assert proc.returncode == 0
        print("PASS hua debug (DAP breakpoint, stackTrace, variables, continue, stdout)")
    finally:
        if proc.poll() is None:
            proc.kill()


def main():
    with tempfile.TemporaryDirectory(prefix="hua-p3-dbg-") as td:
        root = Path(td)
        test_profile_cpu(root)
        test_dap_debugger(root)
    print("P3 profile & DAP debug tests OK")


if __name__ == "__main__":
    main()
