"""D024-D build. Exercise the installed CLI, the two-argument compiler and C++ independently."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def verify(sdk: Path):
    host = sdk / "bin/hua.exe"
    archive = sdk / "lib/compiler/hua-archive.exe"
    seed = sdk / "lib/bootstrap/compiler.huab"
    assert archive.is_file()
    with tempfile.TemporaryDirectory(prefix="Hua build 迁移 ") as folder:
        work = Path(folder)
        env = os.environ.copy()
        for key in ("HUA_HOME", "HUA_BUILD_BACKEND", "HUA_CHECK_BACKEND"):
            env.pop(key, None)

        def call(*args, rc=0, backend="", tool=host, extra=None):
            child = dict(env, **(extra or {}))
            if backend:
                child["HUA_BUILD_BACKEND"] = backend
            proc = subprocess.run([tool, *args], cwd=work, env=child, capture_output=True,
                                  encoding="utf8", timeout=30)
            assert proc.returncode == rc, proc
            if rc == 0:
                assert not proc.stderr, proc
            else:
                assert not proc.stdout, proc
            return proc

        source = work / "示例 v1.2.hua"
        output = source.with_suffix(".huab")
        source.write_text('import std.alg_integer as alg\nimport std.fs as fs\n'
                          'fn main() { let used=fs.write_text("ran.txt","yes")\n'
                          'print(alg.lower_bound([1,3,5],4)) }\n', encoding="utf8")
        # A project must not select the compiler executable.
        (work / archive.name).write_bytes(b"not an executable")
        (work / "manifest.json").write_text("{}", encoding="utf8")
        assert call("build", source.name).stdout == f"Built {output.name}\n"
        raw = output.read_bytes()
        assert raw[:4] == b"HUAB"
        assert call("check", output).stdout == "OK\n"
        for backend in ("hua", "host"):
            target = work / ("custom " + backend + ".huab")
            assert call("build", source, "-o", target, backend=backend).stdout == f"Built {target}\n"
            if backend == "hua":
                assert target.read_bytes() == raw
        direct = work / "direct.huab"
        receipt = json.loads(call(source, direct, tool=archive, extra={"HUA_HOME": str(sdk)}).stdout)
        assert receipt["status"] == "ok" and receipt["file_bytes"] == len(raw)
        assert direct.read_bytes() == raw
        seeded = work / "seed.huab"
        receipt = json.loads(call("run", seed, "--execution-profile", "compiler",
                                  "--", source, seeded).stdout)
        assert receipt["status"] == "ok" and seeded.read_bytes() == raw
        assert not (work / "ran.txt").exists()
        source.unlink()
        for target in (output, work / "custom host.huab", direct, seeded):
            assert call("run", target).stdout == "2\n"
        assert (work / "ran.txt").read_text() == "yes"

        usage = call("help").stdout
        for args in ([], [output], [source, "-o"], [source, "--out", output],
                     [source, "-o", "bad.exe"], [source, "-o", output, "more"]):
            assert call("build", *args, rc=2).stderr == "error[E0004]: invalid command arguments\n" + usage
        assert "E0001" in call("build", source, rc=1).stderr
        assert "HUA_BUILD_BACKEND" in call("build", source, backend="other", rc=2).stderr
        for body, expected in [(b"fn main() { print(missing) }", "E3001"),
                               (b"fn main( {", "E2001"), (b"\xff", "E1009"),
                               (b"let " + b"z"*4097 + b"=1", "E6002")]:
            source.write_bytes(body)
            error = call("build", source, "-o", output, rc=1).stderr
            assert f"error[{expected}]" in error, error[:200]
            if expected == "E3001":
                assert "missing" in error and ":1:19" in error and "^" in error
            assert output.read_bytes() == raw
        # A compiler receipt is still JSON, including when compilation fails.
        error = json.loads(call(source, direct, tool=archive).stdout)
        assert error["status"] == "error" and direct.read_bytes() == raw
        source.write_text("fn main(){print(8)}", encoding="utf8")
        assert "E0001" in call("build", source, "-o", "absent/a.huab", rc=1).stderr
        blocked = work / "folder.huab"
        blocked.mkdir()
        assert "E0001" in call("build", source, "-o", blocked, rc=1).stderr
        assert blocked.is_dir() and not list(work.glob("hua-huab-*"))
        assert call("build", source).stdout == f"Built {output}\n"
        assert call("run", output).stdout == "8\n"
        # An unannotated parameter distinguishes the automatic route from strict mode.
        source.write_text("fn f(x) {}\nfn main(){print(9)}", encoding="utf8")
        before = output.read_bytes()
        assert "E8201" in call("build", source, backend="hua", rc=1).stderr
        assert output.read_bytes() == before
        assert call("check", source).stdout == "OK\n"
        call("build", source)
        assert call("run", output).stdout == "9\n"

        # Standalone host supports bytecode without a configured SDK.
        bare = work / "bare/bin"
        bare.mkdir(parents=True)
        for file in ("hua.exe", "wasmtime.dll"):
            shutil.copy2(host.parent / file, bare / file)
        source.write_text("fn main(){print(10)}", encoding="utf8")
        call("build", source, tool=bare / "hua.exe")
        assert call("run", output, tool=bare / "hua.exe").stdout == "10\n"
        assert "E0001" in call("build", source, tool=bare / "hua.exe", backend="hua", rc=1,
                               extra={"HUA_HOME": str(sdk)}).stderr
    print("D024-D build driver, archive parity, diagnostics, publication and fallback passed")


if __name__ == "__main__":
    verify(Path(sys.argv[1]).resolve())
