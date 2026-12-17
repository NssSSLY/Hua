"""D024-D byte-for-byte checks for the compiler frontend and its host handoff."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ENTRY = Path(__file__).resolve().parents[1] / "selfhost/cli_preview.hua"
HELP = [("help",), ("--help",)]
VERSION = [("version",), ("--version",)]
INVALID = [
    (), ("",), (" ",), ("HELP",), ("未知 命令",), ("unknown", "file"),
    ("--unknown",), ("-h",), ("-v",), ("-V",), ("--help=1",), ("--version=",),
    ("--",), ("--", "help"), ("--", "--version"), ("other", "--help"),
    ("help", "check"), ("--help", "--"), ("version", ""), ("--version", "多余"),
    ("help", "--version"), ("version", "--", "arg"),
]
INVALID_FMT = [
    ("fmt",), ("fmt", ""), ("fmt", "--check"), ("fmt", "--help"),
    ("fmt", ".hua"), ("fmt", "./.hua"), ("fmt", "dir/.hua"), ("fmt", "x.HUA"),
    ("fmt", "x.hua/"), ("fmt", "x.hua/."), ("fmt", "x.hua/dir/.."),
    ("fmt", "--write", "x.txt"), ("fmt", "--stdout", "x.hua"),
    ("fmt", "--", "x.hua"), ("fmt", "--unknown", "x.hua"),
    ("fmt", "x.hua", "--check"), ("fmt", "--check", "--write", "x.hua"),
]
# A valid fmt must select a specific action, never the generic host route (125).
FMT_ROUTES = {
    ("fmt", "空 格.hua"): 122,
    ("fmt", "--check", "dir/输入.hua"): 123,
    ("fmt", "--write", "--flag.hua"): 124,
    ("fmt", ".hidden.hua"): 122,
    ("fmt", "..hua"): 122,
}
if os.name == "nt":
    INVALID_FMT.append(("fmt", "dir\\.hua"))
else:
    FMT_ROUTES[("fmt", "dir\\.hua")] = 122
INVALID_CHECK = [
    ("check",), ("check", "--", "file.hua"), ("check", "input", "--"),
    ("check", "file.huab", "--help"), ("check", "a", "b"),
    ("check", "file.hua", "--execution-profile", "compiler"),
]
# check takes one literal path, including empty and option-like arguments.
CHECK_PATHS = ("", "--", "--help", "输入 文件.hua", "无后缀", "档 案.huab", ".huab", "x.HUAB")
INVALID_BUILD = [
    ("build",), ("build", "--release"), ("build", "x", "-o"),
    ("build", "x", "--help"), ("build", "--", "x"), ("build", "-o", "out.huab"),
    ("build", "x", "--release", "out.huab"), ("build", "x", "-o", ""),
    ("build", "x", "-o", "out.exe"), ("build", "x", "-o", "out.HUAB"),
    ("build", "x", "-o", ".huab"), ("build", "x", "-o", "dir/.huab"),
    ("build", "x", "-o", "out.huab/"), ("build", "x", "-o", "out.huab/."),
    ("build", "x", "-o", "a.huab", "-o", "b.huab"),
    ("build", "in.huab"), ("build", "..huab", "-o", "out.huab"),
    ("build", "--release", "x", "-o"), ("build", "--release", "x", "--"),
    ("build", "--release", "x", "--output", "out"),
    ("build", "--release", "x", "-o", "out", "--help"),
    ("build", "--release", "x", "-o", "a", "-o", "b"),
]
# First operand selects the mode. A supplied empty native destination is not omitted.
BUILD_ROUTES = {
    ("build", name): 117 for name in
    ("", "--", "--help", "-o", "无 后缀", "dir/.huab", "x.HUAB", "dir.huab/")
}
BUILD_ROUTES.update({
    ("build", "--输入 文件.hua", "-o", "目录/程序 名.huab"): 118,
    ("build", "x", "-o", "..huab"): 118,
    ("build", "--release", "--help"): 119,
    ("build", "--release", "源码 文件.hua"): 119,
    ("build", "--release", "--release"): 119,
    ("build", "--release", "x.huab", "-o", "程序 名"): 120,
    ("build", "--release", "x", "-o", ""): 120,
    ("build", "--release", "x", "-o", "a.exe"): 120,
})
RELEASE = ("--release-sdk-inputs", "--release-sdk-inputs-v2", "--release-sdk-digests-v2")
HOST = ("ast", "run", "interpret", "bytecode", "test", "bench",
        "pkg", "debug", "lsp", "native", "typed-ast", *RELEASE)


def invoke(work, command):
    result = subprocess.run(command, cwd=work, input=b"stdin", capture_output=True, timeout=15)
    return result.returncode, result.stdout, result.stderr


def expect(work, command, expected):
    actual = invoke(work, command)
    assert actual == expected, (command, actual, expected)


def baseline(work, hua):
    # Compare raw platform bytes, including the final newline and the empty stream.
    newline = os.linesep.encode()
    code, usage, error = invoke(work, [hua, "help"])
    assert code == 0 and not error and usage.startswith(b"Hua language" + newline + b"Usage:")
    assert usage.endswith(b"       hua lsp" + newline)
    version = newline.join([b"Hua 0.1.0-dev", b"spec 0.1", b"abi 1", b"bytecode 6", b""])
    invalid = b"error[E0004]: invalid command arguments" + newline + usage
    cases = {args: (0, usage, b"") for args in HELP}
    cases.update({args: (0, version, b"") for args in VERSION})
    cases.update({args: (2, b"", invalid) for args in INVALID + INVALID_FMT + INVALID_CHECK + INVALID_BUILD})
    for args, expected in cases.items():
        expect(work, [hua, *args], expected)
    return cases


def check_frontend(work, prefix, cases):
    for args, expected in cases.items():
        expect(work, [*prefix, *args], expected)
    for routes in (FMT_ROUTES, BUILD_ROUTES):
        for args, route in routes.items():
            expect(work, [*prefix, *args], (route, b"", b""))
    for path in CHECK_PATHS:
        expect(work, [*prefix, "check", path], (121, b"", b""))
    for verb in HOST:
        expect(work, [*prefix, verb, "--", "--help", ""], (125, b"", b""))
    print(f"PASS {prefix} ({len(cases)} cases, {len(FMT_ROUTES)} fmt routes, "
          f"{len(CHECK_PATHS)} check routes, {len(BUILD_ROUTES)} build routes, {len(HOST)} handoffs)")


def check_preview(work, hua, preview, cases):
    assert not hua.samefile(preview), "compare the preview with a separate host executable"
    for args, expected in cases.items():
        expect(work, [preview, *args], expected)

    def compare(*args):
        expected = invoke(work, [hua, *args])
        expect(work, [preview, *args], expected)
        return expected

    # The delegated program may itself exit 125. It must run exactly once.
    source = work / "输入 参数.hua"
    source.write_text('''import std.os as os
import std.io as io
fn main() {
    print(unwrap(io.read_all()))
    for arg in os.args() { print("[" + arg + "]") }
    if is_err(io.write_err("stderr\\n")) { os.exit(1) }
    os.exit(125)
}
''', encoding="utf-8")
    tail = ("--", "", "中文 空格", "--", "--help", "--version", 'a"b', "end\\")
    for action in ("run", "interpret"):
        code, out, err = compare(action, source, *tail)
        assert code == 125 and b"stdin" in out and b"stderr" in err
    compare("check", source)
    compare("check", "--help")
    compare("run", source, "--unknown")
    compare("run", "--release", source, "missing-separator")
    compare("build", "--release")
    for flag in RELEASE:
        compare(flag, str(work / "linker"), str(work / "missing"))
    compare(RELEASE[0], "", str(work))
    for flag in RELEASE[1:]:
        compare(flag, str(work / "链接 器"), "f:" + str(source), "|", str(work / "头 文件"))

    archive = source.with_suffix(".huab")
    build = ["build", source, "-o", archive]
    receipt = invoke(work, [hua, *build])
    assert receipt[0] == 0, receipt
    original = archive.read_bytes()
    archive.unlink()
    expect(work, [preview, *build], receipt)
    assert archive.read_bytes() == original
    source.unlink()
    compare("run", archive, *tail)
    assert compare("check", archive) == (0, b"OK" + os.linesep.encode(), b"")
    print(f"PASS {preview} (top-level, delegation and source-free build/run)")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("hua", type=Path)
    target = parser.add_mutually_exclusive_group()
    target.add_argument("--preview", type=Path)
    target.add_argument("--archive", type=Path, help="HUAB produced by the bootstrap compiler")
    target.add_argument("--native", type=Path, help="standalone frontend with native argv separator")
    args = parser.parse_args()
    hua = args.hua.resolve()
    with tempfile.TemporaryDirectory(dir=hua.parent, prefix="cli-frontend-") as temp:
        work = Path(temp)
        cases = baseline(work, hua)
        if args.preview:
            check_preview(work, hua, args.preview.resolve(), cases)
        elif args.native:
            check_frontend(work, [args.native.resolve(), "--"], cases)
        elif args.archive:
            check_frontend(work, [hua, "run", args.archive.resolve(), "--"], cases)
        else:
            entry = work / ENTRY.name
            shutil.copyfile(ENTRY, entry)
            expect(work, [hua, "check", entry], (0, b"OK" + os.linesep.encode(), b""))
            for action in ("interpret", "run"):
                check_frontend(work, [hua, action, entry, "--"], cases)
            archive = entry.with_suffix(".huab")
            built = invoke(work, [hua, "build", entry, "-o", archive])
            assert built[0] == 0, built
            entry.unlink()
            check_frontend(work, [hua, "run", archive, "--"], cases)


if __name__ == "__main__":
    main()
