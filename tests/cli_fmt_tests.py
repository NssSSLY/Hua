"""Compare the opt-in fmt route to the compiler CLI with a private formatter SDK."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
NL = os.linesep.encode()


def exercise(work, host, preview):
    sdk = work / "格式 SDK"
    source = sdk / "src/compiler/format_main.hua"
    archive = sdk / "lib/compiler/format.huab"
    target = work / "--输入 文件.hua"
    name = target.name
    raw = b'fn main(){\nprint("OK")\n}\n'
    formatted = b'fn main() {\n    print("OK")\n}\n'

    def run(exe, *args, home=sdk):
        p = subprocess.run([exe, *args], cwd=work, env=dict(os.environ, HUA_HOME=str(home)),
                           capture_output=True, timeout=30)
        return p.returncode, p.stdout, p.stderr

    def compare(*args, data=raw, updated=None, home=sdk):
        results = []
        for exe in (host, preview):
            target.write_bytes(data)
            # Backdate the file so even a same-content rewrite is detectable.
            os.utime(target, (1000000000, 1000000000))
            stamp = target.stat().st_mtime_ns
            result = run(exe, "fmt", *args, home=home)
            assert target.read_bytes() == (data if updated is None else updated), (exe, args, result)
            if updated is None:
                assert target.stat().st_mtime_ns == stamp, (exe, args, "unexpected write")
            assert not list(work.glob(".hua-fmt-*")), (exe, args, "temporary file left behind")
            results.append(result)
        assert results[0] == results[1], (args, results)
        return results[0]

    # Usage errors must win over SDK discovery.
    assert compare("--stdout", name) == run(host, "fmt")
    assert compare("--write", name) == (1, b"", b"error[E0001]: Hua formatter is missing from the SDK" + NL)
    assert compare(name, home="relative") == (1, b"", b"error[E0001]: cannot locate the Hua formatter SDK" + NL)

    source.parent.mkdir(parents=True)
    for module in ("format_main.hua", "lexer.hua", "parser.hua", "ast_pool.hua"):
        shutil.copyfile(ROOT / "selfhost" / module, source.parent / module)
    assert compare(name) == (0, formatted, b"")  # source-only SDK

    archive.parent.mkdir(parents=True)
    built = run(host, "build", source, "-o", archive)
    assert built[0] == 0, built
    # The archive takes precedence. A formatter's exit is not a new dispatch.
    source.write_text("import std.os as os\nfn main() { os.exit(124) }\n", encoding="utf-8")
    for bom, newline in [(b"", b"\n"), (b"\xef\xbb\xbf", b"\r\n")]:
        original = bom + raw.replace(b"\n", newline)
        expected = bom + formatted.replace(b"\n", newline)
        assert compare(name, data=original) == (0, expected, b"")
        assert compare("--check", name, data=original) == (
            1, b"", name.encode() + b": formatting needed" + NL)
        assert compare("--write", name, data=original, updated=expected) == (0, b"", b"")
        assert compare("--write", name, data=expected) == (0, b"", b"")
        assert compare("--check", name, data=expected) == (0, b"", b"")

    for bad in (b"fn main( {\n", b"# invalid: \xff\n", b"#" * 131073):
        code, out, err = compare("--write", name, data=bad)
        assert code == 1 and not out and err.startswith(name.encode() + b":"), err
    code, out, err = compare("--write", "missing.hua")
    assert code == 1 and not out and err and not (work / "missing.hua").exists()

    # A real formatter workload that exceeds the default VM's step budget.
    large = b"print(1)\n" * 300
    target.write_bytes(large)
    code, out, err = run(host, "run", archive, "--", "--stdout", name)
    assert code == 1 and not out and b"E4099" in err, (code, err)
    assert compare(name, data=large) == (0, large, b"")

    archive.write_bytes(b"corrupt")
    code, out, err = compare("--write", name)
    assert code == 1 and not out and b"E6002" in err, (code, err)
    archive.unlink()
    assert compare("--check", name) == (124, b"", b"")


if __name__ == "__main__":
    host, preview = (Path(arg).resolve() for arg in sys.argv[1:])
    assert not host.samefile(preview)
    with tempfile.TemporaryDirectory(dir=host.parent, prefix="cli-fmt-") as folder:
        exercise(Path(folder), host, preview)
    print("PASS fmt SDK selection, compiler budget, raw streams and file updates")
