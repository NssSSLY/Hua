"""CLI contracts: exit status, diagnostics, Unicode paths and complete AST output."""
from pathlib import Path
import subprocess
import sys
import re
import tempfile

exe, root = Path(sys.argv[1]), Path(sys.argv[2])
checks = 0

def run(args, code, stdout=None, stderr=None):
    global checks
    result = subprocess.run([str(exe), *map(str, args)], capture_output=True,
                            text=True, encoding="utf-8", timeout=10)
    assert result.returncode == code, (args, result.returncode, result.stdout, result.stderr)
    if stdout is not None:
        assert stdout in result.stdout, (args, result.stdout)
    if stderr is not None:
        assert stderr in result.stderr, (args, result.stderr)
    checks += 1
    return result

run(["version"], 0, "Hua 0.1.0-dev\nspec 0.1\nabi 1\nbytecode 6\n")
run(["--version"], 0, "Hua 0.1.0-dev")
run(["--help"], 0, "Usage:")
for args in ([], ["run"], ["ast"], ["check"], ["version", "extra"], ["unknown", "file"]):
    run(args, 2, stderr="Usage:")
run(["check", root / "does-not-exist.hua"], 1, stderr="error[E0001]")
for path in sorted((root / "examples").glob("*.hua")):
    run(["ast", path], 0, "(Program")
    if path.name == "unsafe_parse.hua":
        result=run(["check", path], 1, stderr="error[E3008]")
        assert not result.stdout
    else:
        run(["check", path], 0, "OK\n")
result = run(["check", root / "tests/spec/101_invalid_binding.hua"], 1,
             stderr="101_invalid_binding.hua:1:5")
assert not result.stdout and "let = 1" in result.stderr and "^" in result.stderr
assert "error[E2001]" in result.stderr
with tempfile.TemporaryDirectory(prefix="hua-cli-", dir=exe.resolve().parent) as temp:
    path = Path(temp) / "中文路径 测试.hua"
    path.write_bytes(b"\xef\xbb\xbffn main() {\r\n    print(\"Hua\")\r\n}\r\n")
    run(["check", path], 0, "OK\n")
    path.write_text('let text = "中文"\n', encoding="utf-8")
    run(["ast", path], 0, '(String "中文")')
    path.write_bytes(b'let x = "\xc0\xaf"\n')
    run(["check", path], 1, stderr="error[E1009]")
    path.write_text("let x = 5 // 2\n", encoding="utf-8")
    run(["check", path], 0, "OK\n")
    path.write_text("print(5 / 2, 5 // 2)\n", encoding="utf-8")
    run(["run", path], 0, "2.5 2\n")
    path.write_bytes(b"\xef\xbb\xbf#!/usr/bin/env hua\r\n## docs\r\n#** docs #* nested *# **#\r\nprint(7/2,7//2,7%2,2**3)# tail\r\n")
    run(["check", path], 0, "OK\n")
    run(["run", path], 0, "3.5 3 1 8\n")
    path.write_text("// old comment\n", encoding="utf-8")
    run(["check", path], 1, stderr="error[E2001]")
    path.write_text("#* outer #* inner *#\n", encoding="utf-8")
    run(["check", path], 1, stderr="error[E1005]")
    path.write_text("print(\"must not run\")\nlet x=1\nx=2\n", encoding="utf-8")
    result = run(["run", path], 1, stderr="error[E3003]")
    assert not result.stdout
    path.write_text('fn main() { print(42) }\n', encoding="utf-8")
    archive = path.with_suffix(".huab")
    run(["build", path, "-o", archive], 0)
    prior = archive.read_bytes()
    path.write_text(
        'fn first() { print(missing_first) }\n'
        'fn second() { print(missing_second) }\n'
        'fn third() { print(missing_third) }\n'
        'fn main() { print("must not run") }\n', encoding="utf-8")
    result = run(["check", path], 1)
    names = re.findall(r"error\[E3001\]: undefined name .(missing_\w+).", result.stderr)
    assert names == ["missing_first", "missing_second", "missing_third"], result.stderr
    assert result.stdout == "", result.stdout
    assert run(["check", path], 1).stderr == result.stderr
    assert run(["run", path], 1).stdout == ""
    run(["build", path, "-o", archive], 1)
    assert archive.read_bytes() == prior

    path.write_text(
        'fn main() {\n'
        '    let broken int = "text"\n'
        '    print(broken)\n'
        '    if true {\n'
        '        let inner bool = 1\n'
        '        print(inner)\n'
        '        print(missing_inner)\n'
        '    }\n'
        '    print(missing_outer)\n'
        '}\n', encoding="utf-8")
    result = run(["check", path], 1)
    locations = [int(line) for line in re.findall(r" --> .*:(\d+):\d+", result.stderr)]
    assert locations == [2, 5, 7, 9], result.stderr
    assert result.stderr.count("error[E3004]") == 2, result.stderr
    assert result.stderr.count("error[E3001]") == 2, result.stderr
    assert run(["check", path], 1).stderr == result.stderr

    helper = Path(temp) / "helper.hua"
    helper.write_text('fn one() {\n    let a = \n}\nfn two() {\n    let b = \n}\n', encoding="utf-8")
    path.write_text('import helper as helper\nfn main() {}\n', encoding="utf-8")
    result = run(["check", path], 1, stderr="helper.hua")
    assert result.stderr.count("error[E2001]") == 2, result.stderr
    assert result.stderr.count("note: imported from") == 2, result.stderr

    path.write_text("".join(f"fn bad_{i}() {{ print(undefined_{i}) }}\n" for i in range(40)),
                    encoding="utf-8")
    result = run(["check", path], 1)
    lines = [int(line) for line in re.findall(r" --> .*:(\d+):\d+", result.stderr)]
    assert len(lines) == 32 and lines == sorted(set(lines)), result.stderr
    path.write_text(
        'import std.result as result\n'
        'var calls = 0\n'
        'fn recover(e int) int { calls += 1\n return e + 10 }\n'
        'fn describe(e int) string { calls += 1\n return str(e) }\n'
        'fn unit() Result<void,int> { return ok() }\n'
        'fn main() {\n'
        '    let good Result<int,int> = ok(2)\n'
        '    let bad Result<int,int> = err(3)\n'
        '    print(unwrap(result.map_err(good,describe)),calls)\n'
        '    print(unwrap_err(result.map_err(bad,describe)),calls)\n'
        '    print(result.unwrap_or_else(good,recover),calls)\n'
        '    print(result.unwrap_or_else(bad,recover),calls)\n'
        '    result.ignore(unit())\n'
        '    print(is_ok(result.map_err(unit(),describe)),calls)\n'
        '    let discarded = unit()\n'
        '    unit()\n'
        '}\n', encoding="utf-8")
    result = run(["check", path], 0, stdout="OK\n")
    assert result.stderr.count("warning[W3001]") == 2, result.stderr
    assert "unused local Result binding" in result.stderr, result.stderr
    assert "unused Result value" in result.stderr, result.stderr
    expected = "2 0\n3 1\n2 1\n13 2\ntrue 2\n"
    assert run(["interpret", path], 0, stdout=expected).stderr == ""
    assert run(["run", path], 0, stdout=expected).stderr == ""
    run(["build", path, "-o", archive], 0)
    assert run(["run", archive], 0, stdout=expected).stderr == ""

    path.write_bytes(b" " * (16 * 1024 * 1024 + 1))
    run(["check", path], 1, stderr="exceeds 16 MiB")
print(f"{checks} CLI contract checks passed")
