"""Exercise the opt-in build routes against a separate compiler, with real outputs."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
NL = os.linesep.encode()
SOURCE = b'import std.os as os\nfn main() {\n    print(42)\n    for arg in os.args() { print(arg) }\n}\n'
TAIL = ("--", "中文 空格", "", "--", "--release", "-o")
RAN = (0, NL.join([b"42", *(arg.encode() for arg in TAIL[1:]), b""]), b"")


def run(work, exe, *args, **env):
    result = subprocess.run([exe, *args], cwd=work, stdin=subprocess.DEVNULL, capture_output=True,
                            env=dict(os.environ, **env), timeout=60)
    return result.returncode, result.stdout, result.stderr


def built(path):
    return 0, b"Built " + str(path).encode() + NL, b""


def failure(work, compilers, args, status, code, **env):
    # Detect a same-content rewrite or a leaked temporary output as well as data loss.
    def snapshot():
        return {p: (p.stat().st_mtime_ns, p.read_bytes()) if p.is_file() else None
                for p in work.rglob("*")}

    before = snapshot()
    results = []
    for exe in compilers:
        result = run(work, exe, "build", *args, **env)
        assert result[:2] == (status, b""), (exe, args, result)
        assert (result[2].startswith(code) if code else not result[2]), (exe, args, result)
        assert snapshot() == before, (exe, args, "changed files on failure")
        results.append(result)
    assert results[0] == results[1], (args, results)


def archives(work, compilers):
    (work / "目标 目录").mkdir()
    for name, output in [
        ("--help", None), ("--", None), ("-o", None), (".huab", None),
        ("文件.HUAB", "大小写.huab"), ("无 后缀", None), ("项目 源.hua", None),
        ("--输入.hua", Path("目标 目录") / "结果 文件.huab"), ("源", "..huab"),
    ]:
        source = work / name
        target = Path(output) if output else Path(name).with_suffix(".huab")
        path = work / target
        args = [name] if output is None else [name, "-o", output]
        images = []
        for exe in compilers:
            source.write_bytes(SOURCE)
            path.write_bytes(b"old")
            result = run(work, exe, "build", *args)
            assert result == built(target), (exe, args, result)
            assert source.read_bytes() == SOURCE
            images.append(path.read_bytes())
            source.unlink()
            assert run(work, exe, "check", target) == (0, b"OK" + NL, b"")
            assert run(work, exe, "run", target, *TAIL) == RAN
        assert images[0] == images[1] and images[0].startswith(b"HUAB"), args

    # A user program may itself return any private build route.
    for status in range(117, 121):
        program = work / "exit.hua"
        program.write_bytes(f"import std.os as os\nfn main() {{ os.exit({status}) }}\n".encode())
        assert run(work, compilers[1], "build", program) == built(program.with_suffix(".huab"))
        program.unlink()
        assert run(work, compilers[1], "run", "exit.huab") == (status, b"", b"")

    source = work / "项目 源.hua"
    previous = source.with_suffix(".huab")
    for data, error in [(b"fn main( {\n", b"error[E2"), (b"print(missing)\n", b"error[E3001]"),
                        (b"#\xff\n", b"error[E1009]")]:
        source.write_bytes(data)
        for args in [(source,), (source, "-o", previous)]:
            failure(work, compilers, args, 1, error)
    source.write_bytes(SOURCE)
    failure(work, compilers, ("missing.hua", "-o", previous), 1, b"error[E0001]")
    failure(work, compilers, (source, "-o", "missing/out.huab"), 1, b"error[E0001]")
    for args in [(previous,), (source, "-o", source), (source, "-o", previous, "-o", "b.huab")]:
        failure(work, compilers, args, 2, b"error[E0004]")
    assert run(work, compilers[1], "run", previous, *TAIL) == RAN


def linux_release(root, compilers, cxx, libraries):
    # The Linux driver locates its SDK via /proc/self/exe, not HUA_HOME.
    sdk = root / "测试 SDK"
    (sdk / "bin").mkdir(parents=True)
    pair = [sdk / "bin" / name for name in ("hua", "hua_cli_preview")]
    for src, dst in zip(compilers, pair):
        shutil.copy2(src, dst)
    work = root / "原生 项目"
    work.mkdir()
    source = work / "项目 源.hua"
    source.write_bytes(SOURCE)
    target = work / "发布 结果"
    target.write_bytes(b"old")
    explicit = ("--release", source.name, "-o", target.name)
    failure(work, pair, explicit, 1, b"error[E0001]: native release requires")
    (sdk / "include").symlink_to(ROOT / "include", target_is_directory=True)
    (sdk / "lib").symlink_to(libraries, target_is_directory=True)

    for args, path in [(("--release", source.name), source.with_suffix("")), (explicit, target)]:
        path.write_bytes(b"old")
        for exe in pair:
            source.write_bytes(SOURCE)
            result = run(work, exe, "build", *args, HUA_CXX=cxx)
            assert result == built(path.name), (exe, args, result)
            source.unlink()
            assert run(work, path, *TAIL) == RAN
    source.write_bytes(SOURCE)
    failure(work, pair, ("--release", source.name, "-o", source.name), 2,
            b"error[E0004]: native output must be different")
    failure(work, pair, ("--release", source.name, "-o", ""), 1, b"error[E0001]")
    failure(work, pair, ("--release", "--help"), 2, b"error[E0004]: native output must be different")
    failure(work, pair, explicit, 1, b"", HUA_CXX="/bin/false")
    source.write_bytes(b"print(missing)\n")
    failure(work, pair, explicit, 1, b"error[E3001]", HUA_CXX=cxx)
    # Release reads its input as source even when the filename ends in .huab.
    (work / "src.huab").write_bytes(source.read_bytes())
    failure(work, pair, ("--release", "src.huab", "-o", target.name), 1, b"error[E3001]")
    assert run(work, target, *TAIL) == RAN


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host", type=Path)
    parser.add_argument("preview", type=Path)
    parser.add_argument("--linux-release", nargs=2, metavar=("CXX", "LIB_DIR"))
    options = parser.parse_args()
    pair = options.host.resolve(), options.preview.resolve()
    assert not pair[0].samefile(pair[1])
    with tempfile.TemporaryDirectory(dir=pair[0].parent, prefix="cli-build-") as folder:
        if options.linux_release:
            compiler, lib = options.linux_release
            linux_release(Path(folder), pair, compiler, Path(lib).resolve())
            print("PASS Linux release SDK, default and explicit outputs, argv and failure preservation")
        else:
            archives(Path(folder), pair)
            print("PASS archive names, raw receipts, HUAB bytes, source-free execution and failed builds")
