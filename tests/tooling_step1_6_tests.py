"""Regression contract for the benchmark runner and the lossless formatter."""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def call(hua, env, *args, status=0, timeout=45):
    result = subprocess.run([hua, *args], env=env, capture_output=True, timeout=timeout)
    assert result.returncode == status, (args, result.returncode, result.stdout, result.stderr)
    return result


def benchmarks(hua, sdk, project, env):
    source = project / "bench.hua"
    (project / "lib.hua").write_text(
        '@bench\npub fn imported() { print("imported") }\n', encoding="utf-8")
    source.write_text('''
import lib as lib
var calls = 0
@bench
fn count() {
    calls += 1
    print(calls)
}
@bench
fn checked() Result<void> { return ok() }
@bench
fn failing() Result<void> { return err("benchmark error") }
fn main() { print("normal") }
''', encoding="utf-8")
    assert call(hua, env, "run", source).stdout.strip() == b"normal"
    count = call(hua, env, "bench", source, "--filter", "count", "--warmup", "1",
                 "--samples", "2", "--iterations", "3")
    rows = count.stdout.splitlines()
    assert rows[:-1] == [str(n).encode() for n in range(1,10)], rows
    assert re.fullmatch(rb"BENCH count median_ns/op=\d+ samples=2 iterations=3 warmup=1 profile=default", rows[-1]), rows
    complete = call(hua, env, "bench", source, "--warmup", "0", "--samples", "1", status=1)
    assert b"BENCH count" in complete.stdout and b"BENCH checked" in complete.stdout
    assert b"imported" not in complete.stdout and b"BENCH failing" not in complete.stdout
    assert b"FAIL failing" in complete.stderr and b"benchmark error" in complete.stderr
    call(hua, env, "bench", source, "--filter", "missing", status=1)
    compiler = call(hua, env, "bench", source, "--filter", "checked", "--execution-profile", "compiler")
    assert b"profile=compiler" in compiler.stdout
    for options in [("--samples", "0"), ("--warmup", "-1"), ("--iterations", "10000", "--samples", "100")]:
        call(hua, env, "bench", source, *options, status=2)

    for text in [
        "@bench\nfn bad(x int) {}",
        "@bench\nfn bad() int { return 1 }",
        "@bench\nasync fn bad() {}",
        "fn main() {\n@bench\nfn bad() {}\n}",
        "struct S {}\n@bench\nfn S.bad() {}",
    ]:
        invalid = project / "invalid-bench.hua"
        invalid.write_text(text, encoding="utf-8")
        fault = call(hua, env, "check", invalid, status=1)
        assert b"E3004" in fault.stderr and b"@bench" in fault.stderr, fault.stderr
    if sdk:
        archive = project / "bench.huab"
        receipt = call(sdk / "lib/compiler/hua-archive.exe", env, source, archive)
        assert b'"status":"ok"' in receipt.stdout, receipt.stdout
        assert call(hua, env, "run", archive).stdout.strip() == b"normal"
        exe = project / "bench.exe"
        call(hua, env, "build", "--release", source, "-o", exe, timeout=120)
        assert call(exe, env).stdout.strip() == b"normal"


def formatter(hua, project, env):
    original = '# 中文\nfn main(){\nvar x=8//2 # keep  \n#** note\n  #* nested *#\n**#\nif x==4{\n print("x+#",x+1)\n}\n}'
    expected = '# 中文\nfn main() {\n    var x = 8 // 2 # keep  \n    #** note\n  #* nested *#\n**#\n    if x == 4 {\n        print("x+#", x + 1)\n    }\n}\n'
    source = project / "带空格 sample.hua"
    source.write_bytes(original.encode())
    archive = Path(env["HUA_HOME"]) / "lib/compiler/format.huab"
    call(hua, env, "run", archive, "--", "--unknown", source, status=2)
    assert source.read_bytes() == original.encode()
    for bom, newline in [(b"", "\n"), (b"\xef\xbb\xbf", "\r\n")]:
        content = bom + original.replace("\n", newline).encode()
        formatted = bom + expected.replace("\n", newline).encode()
        source.write_bytes(content)
        assert call(hua, env, "fmt", source).stdout == formatted
        call(hua, env, "fmt", "--check", source, status=1)
        assert source.read_bytes() == content
        before = call(hua, env, "run", source).stdout
        call(hua, env, "fmt", "--write", source)
        assert source.read_bytes() == formatted
        assert before == call(hua, env, "run", source).stdout
        assert call(hua, env, "fmt", source).stdout == formatted
        call(hua, env, "fmt", "--check", source)
        before = source.stat().st_mtime_ns
        call(hua, env, "fmt", "--write", source)
        assert source.stat().st_mtime_ns == before
    for bad in (b"fn main( {\n", b"#" + b"x"*131072, b"# invalid UTF-8: \xff"):
        source.write_bytes(bad)
        call(hua, env, "fmt", "--write", source, status=1)
        assert source.read_bytes() == bad
        assert not list(project.glob(".hua-fmt-*"))


def main():
    cli = argparse.ArgumentParser()
    cli.add_argument("hua", type=Path)
    cli.add_argument("--sdk", type=Path)
    args = cli.parse_args()
    hua = args.hua.resolve()
    with tempfile.TemporaryDirectory(prefix="hua-tooling-") as folder:
        project = Path(folder)
        sdk = args.sdk.resolve() if args.sdk else project / "sdk"
        if not args.sdk:
            shutil.copytree(ROOT / "selfhost", sdk / "src/compiler",
                            ignore=shutil.ignore_patterns("*.py", "*.ps1", "*.md", "*.json"))
        env = dict(os.environ, HUA_HOME=str(sdk))
        if not args.sdk:
            archive = sdk / "lib/compiler/format.huab"
            archive.parent.mkdir(parents=True)
            call(hua, env, "build", sdk / "src/compiler/format_main.hua", "-o", archive)
        benchmarks(hua, sdk if args.sdk else None, project, env)
        formatter(hua, project, env)
    print("1.6 benchmark and formatter passed")


if __name__ == "__main__":
    main()
