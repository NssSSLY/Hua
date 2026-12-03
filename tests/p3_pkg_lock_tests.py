import json
import subprocess
import sys
import tempfile
from pathlib import Path

HUA = Path(sys.argv[1]).resolve()


def run(*args):
    return subprocess.run([str(HUA), *map(str, args)], capture_output=True, text=True, timeout=20)


def main():
    with tempfile.TemporaryDirectory(prefix="hua-p3-pkg-") as td:
        root = Path(td)
        app = root / "app"
        lib = root / "mylib"
        app.mkdir()
        lib.mkdir()

        (lib / "hua.package.json").write_text(json.dumps({
            "schema": "hua.package.v1",
            "name": "mylib",
            "version": "0.1.0",
        }), encoding="utf-8")
        (lib / "lib.hua").write_text("pub fn answer() int { return 42 }\n", encoding="utf-8")

        (app / "hua.package.json").write_text(json.dumps({
            "schema": "hua.package.v1",
            "name": "app",
            "version": "1.0.0",
            "dependencies": {"mylib": "../mylib"},
        }), encoding="utf-8")
        (app / "main.hua").write_text("fn main() { print(42) }\n", encoding="utf-8")

        # 1. check before lock -> fails
        r0 = run("pkg", "check", app)
        assert r0.returncode != 0 and "missing hua.lock" in r0.stderr, (r0.returncode, r0.stderr)

        # 2. lock -> succeeds and creates hua.lock with both packages
        r1 = run("pkg", "lock", app)
        assert r1.returncode == 0, r1.stderr
        lock = json.loads((app / "hua.lock").read_text(encoding="utf-8"))
        assert lock["schema"] == "hua.lock.v1"
        assert set(lock["packages"].keys()) == {"app", "mylib"}, lock

        # 3. check -> passes
        r2 = run("pkg", "check", app)
        assert r2.returncode == 0 and "2 package(s) verified" in r2.stdout, (r2.stdout, r2.stderr)

        # 4. tamper dependency source -> check fails!
        (lib / "lib.hua").write_text("pub fn answer() int { return 99 }\n", encoding="utf-8")
        r3 = run("pkg", "check", app)
        assert r3.returncode != 0 and "integrity mismatch" in r3.stderr, (r3.returncode, r3.stderr)

        # 5. re-lock -> check passes again
        assert run("pkg", "lock", app).returncode == 0
        assert run("pkg", "check", app).returncode == 0
        print("P3 hua.lock & hua pkg lock/check tests OK")


if __name__ == "__main__":
    main()
