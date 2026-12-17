"""Compare the opt-in check route to the host, including diagnostics and HUAB validation."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

NL = os.linesep.encode()
OK = (0, b"OK" + NL, b"")


def exercise(work, host, preview):
    def run(exe, *args, cwd=work):
        result = subprocess.run([exe, *args], cwd=cwd, stdin=subprocess.DEVNULL,
                                capture_output=True, timeout=15)
        return result.returncode, result.stdout, result.stderr

    def compare(name, *, cwd=work):
        expected = run(host, "check", name, cwd=cwd)
        actual = run(preview, "check", name, cwd=cwd)
        assert actual == expected, (name, actual, expected)
        return actual

    def error(name, code):
        status, out, err = compare(name)
        assert status == 1 and not out and err.startswith(b"error[" + code + b"]"), (name, status, out, err)
        return err

    for name in ("", "--", "--help", "丢失 源码.hua"):
        error(name, b"E0001")
    error("丢失 归档.huab", b"E6002")

    # A lone option is a path. Only a native .huab extension selects the archive reader.
    sentinel = b'fn main() { print("CHECK_EXECUTED") }\n'
    for name in ("--", "--help", ".huab", "file.HUAB", "无 后缀"):
        (work / name).write_bytes(sentinel)
        assert compare(name) == OK

    source = work / "输入 文件.hua"
    source.write_bytes(b"#" * (129 * 1024) + b"\n" + sentinel)
    assert compare(source) == OK
    if sys.platform == "linux":
        # The original CLI requires a usable cwd even with an absolute path.
        previous = Path.cwd()
        try:
            with tempfile.TemporaryDirectory(dir=work) as transient:
                os.chdir(transient)
            status, out, err = compare(source, cwd=None)
            assert status == 1 and not out and err.startswith(b"error[E0001]"), err
        finally:
            os.chdir(previous)
    with source.open("wb") as file:
        file.truncate(16 * 1024 * 1024 + 1)
    assert b"exceeds 16 MiB" in error(source, b"E0001")
    source.write_bytes(b"#\xff\n")
    error(source, b"E1009")

    source.write_bytes(b"fn unit() Result<void,int> { return ok() }\n"
                       b"fn main() {\n    let unused = unit()\n    unit()\n}\n")
    status, out, err = compare(source)
    assert (status, out) == OK[:2] and err.count(b"warning[W3001]") == 2, err
    assert source.name.encode() in err and b":3:5" in err and b":4:5" in err, err

    source.write_bytes(b"fn first() { print(missing_first) }\nfn second() { print(missing_second) }\n")
    err = error(source, b"E3001")
    assert err.count(b"error[E3001]") == 2 and err.index(b"missing_first") < err.index(b"missing_second")
    (work / "helper.hua").write_bytes(b"fn one() {\n    let a = \n}\nfn two() {\n    let b = \n}\n")
    source.write_bytes(b"import helper as helper\nfn main() {}\n")
    err = error(source, b"E2001")
    assert err.count(b"error[E2001]") == err.count(b"note: imported from") == 2, err

    # Demonstrate what execution would print, then require validation only without source.
    source.write_bytes(b'import std.os as os\nfn main() {\n    print("CHECK_EXECUTED")\n    os.exit(121)\n}\n')
    archive = source.with_suffix(".huab")
    built = run(host, "build", source, "-o", archive)
    assert built[0] == 0, built
    source.unlink()
    # Exit 121 belongs to the program and must not trigger the private check route.
    for exe in (host, preview):
        assert run(exe, "run", archive) == (121, b"CHECK_EXECUTED" + NL, b"")
    original = archive.read_bytes()
    assert compare(archive) == OK
    assert not source.exists() and archive.read_bytes() == original
    archive.write_bytes(original[:-1] + bytes([original[-1] ^ 1]))
    assert b"checksum" in error(archive, b"E6002")
    archive.write_bytes(sentinel)
    error(archive, b"E6002")


if __name__ == "__main__":
    host, preview = (Path(arg).resolve() for arg in sys.argv[1:])
    assert not host.samefile(preview)
    with tempfile.TemporaryDirectory(dir=host.parent, prefix="cli-check-") as folder:
        exercise(Path(folder), host, preview)
    print("PASS check raw paths, source limits, diagnostics and non-executing HUAB validation")
