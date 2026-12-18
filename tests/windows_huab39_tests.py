"""Cross-read the two independent HUAB 39 releases using their original Windows hosts."""
import argparse
import hashlib
import os
from pathlib import Path
import subprocess
import tempfile

from task_return_tests import CASES

ROOT = Path(__file__).resolve().parents[1]
DNS = "ed732a1dfacf067b9874504ba145c8b4c3eaa695"
HANDOFF = "768e2849e40a73e86b38867f1794da333d167494"
LOOKUP = """import std.dns as dns
fn main() {
    let addrs = unwrap(dns.lookup_v4("127.0.0.1", 1000))
    print(addrs[0])
}
"""


def historical_host(work, commit):
    folder = work / commit[:7]
    folder.mkdir()
    for name in ("hua.exe", "wasmtime.dll"):
        data = subprocess.check_output(["git", "show", f"{commit}:huaBin/bin/{name}"], cwd=ROOT)
        (folder / name).write_bytes(data)
    return folder / "hua.exe"


def verify(work, host):
    env = {k: v for k, v in os.environ.items() if not k.startswith("HUA_")}
    env["PATH"] = str(Path(os.environ["SystemRoot"]) / "System32")
    env["HUA_BUILD_BACKEND"] = "host"
    dns, handoff = (historical_host(work, ref) for ref in (DNS, HANDOFF))
    (work / "line.txt").write_bytes(b"first\nsecond\n")

    def run(exe, *args, reject=False):
        proc = subprocess.run([exe, *args], cwd=work, env=env, capture_output=True,
                              text=True, encoding="utf-8", timeout=30)
        if reject:
            assert proc.returncode != 0 and not proc.stdout and "E600" in proc.stderr, proc
        else:
            assert proc.returncode == 0, proc
        return proc.stdout

    for name, producer, incompatible, (source, expected) in (
        ("dns", dns, handoff, (LOOKUP, "127.0.0.1\n")),
        ("file", handoff, dns, CASES["relay"]),
        ("tcp", handoff, dns, CASES["tcp_back"]),
    ):
        entry = work / (name + ".hua")
        image = entry.with_suffix(".huab")
        entry.write_text(source.replace("fn main(){", "fn main() {")
                         .replace("fn main() {", 'fn main() {\n print("started")'), encoding="utf-8")
        run(producer, "build", entry, "-o", image)
        entry.unlink()
        data = image.read_bytes()
        assert int.from_bytes(data[8:12], "little") == 39
        for exe in (producer, host):
            run(exe, "check", image)
            assert run(exe, "run", image) == "started\n" + expected
        for command in ("check", "run"):
            run(incompatible, command, image, reject=True)
        image.write_bytes(data[:8] + (38).to_bytes(4, "little") + data[12:])
        run(host, "check", image, reject=True)
        run(host, "run", image, reject=True)
        print(name, "HUAB 39 passed", hashlib.sha256(data).hexdigest(), flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="hua-39-") as tmp:
        verify(Path(tmp), args.host.resolve())
