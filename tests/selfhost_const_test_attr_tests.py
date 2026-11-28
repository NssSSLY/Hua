#!/usr/bin/env python3
"""4-path E2E acceptance tests for selfhost/ const folding, @test & attributes,
and HUA-D010 exhaustive enum/bool match -Wreturn-type zero-warning verification.
"""

from __future__ import annotations

import argparse
import json
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def run_cmd(cmd: list[str], cwd: Path, timeout: int = 120) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        cmd,
        cwd=str(cwd),
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=timeout,
    )


def assert_eq(actual: str, expected: str, label: str) -> None:
    if actual != expected:
        raise AssertionError(f"{label} mismatch:\n  expected: {expected!r}\n  actual:   {actual!r}")


def verify_4_paths(
    name: str,
    files: dict[str, str],
    entry: str,
    expected_stdout: str,
    hua_exe: Path,
    archive_exe: Path,
    tmp_root: Path,
    *,
    expect_no_return_type_warning: bool = False,
) -> None:
    case_dir = tmp_root / name
    case_dir.mkdir(parents=True, exist_ok=True)
    for rel, content in files.items():
        p = case_dir / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(content, encoding="utf-8")
    entry_path = case_dir / entry

    # Path 1: Host VM (`hua run`)
    r1 = run_cmd([str(hua_exe), "run", str(entry_path)], case_dir)
    if r1.returncode != 0:
        raise AssertionError(f"[{name}] Path 1 (hua run) failed:\n{r1.stdout}\n{r1.stderr}")
    assert_eq(r1.stdout, expected_stdout, f"[{name}] Path 1 (hua run)")

    # Path 2: Host HUAB (`hua build` + `hua run`)
    host_huab = case_dir / f"{name}_host.huab"
    r2b = run_cmd([str(hua_exe), "build", str(entry_path), "-o", str(host_huab)], case_dir)
    if r2b.returncode != 0:
        raise AssertionError(f"[{name}] Path 2 (host build) failed:\n{r2b.stdout}\n{r2b.stderr}")
    r2 = run_cmd([str(hua_exe), "run", str(host_huab)], case_dir)
    if r2.returncode != 0:
        raise AssertionError(f"[{name}] Path 2 (host huab run) failed:\n{r2.stdout}\n{r2.stderr}")
    assert_eq(r2.stdout, expected_stdout, f"[{name}] Path 2 (host huab)")

    # Path 3: Selfhost HUAB (`hua-archive.exe` + `hua run`)
    sh_huab = case_dir / f"{name}_selfhost.huab"
    r3b = run_cmd([str(archive_exe), str(entry_path), str(sh_huab)], case_dir)
    if r3b.returncode != 0:
        raise AssertionError(f"[{name}] Path 3 (selfhost archive) failed:\n{r3b.stdout}\n{r3b.stderr}")
    receipt = json.loads(r3b.stdout)
    if receipt.get("status") != "ok":
        raise AssertionError(f"[{name}] Path 3 (selfhost archive) error receipt:\n{r3b.stdout}\n{r3b.stderr}")
    r3 = run_cmd([str(hua_exe), "run", str(sh_huab)], case_dir)
    if r3.returncode != 0:
        raise AssertionError(f"[{name}] Path 3 (selfhost huab run) failed:\n{r3.stdout}\n{r3.stderr}")
    assert_eq(r3.stdout, expected_stdout, f"[{name}] Path 3 (selfhost huab)")

    # Path 4: Selfhost Native (`hua build --release` + execute `.exe`)
    native_exe = case_dir / f"{name}_native.exe"
    r4b = run_cmd([str(hua_exe), "build", "--release", str(entry_path), "-o", str(native_exe)], case_dir)
    if r4b.returncode != 0:
        raise AssertionError(f"[{name}] Path 4 (release build) failed:\n{r4b.stdout}\n{r4b.stderr}")
    if expect_no_return_type_warning and "-Wreturn-type" in r4b.stderr:
        raise AssertionError(f"[{name}] Path 4 emitted -Wreturn-type warning:\n{r4b.stderr}")
    r4 = run_cmd([str(native_exe)], case_dir)
    if r4.returncode != 0:
        raise AssertionError(f"[{name}] Path 4 (native exe run) failed:\n{r4.stdout}\n{r4.stderr}")
    assert_eq(r4.stdout, expected_stdout, f"[{name}] Path 4 (native exe)")


def verify_reject_both(
    name: str,
    code: str,
    expected_code: str,
    hua_exe: Path,
    archive_exe: Path,
    tmp_root: Path,
) -> None:
    case_dir = tmp_root / f"neg_{name}"
    case_dir.mkdir(parents=True, exist_ok=True)
    entry_path = case_dir / "main.hua"
    entry_path.write_text(code, encoding="utf-8")

    # Host check rejection
    rh = run_cmd([str(hua_exe), "check", str(entry_path)], case_dir)
    if rh.returncode == 0 or expected_code not in (rh.stdout + rh.stderr):
        raise AssertionError(f"[neg:{name}] host check expected {expected_code}, got rc={rh.returncode}:\n{rh.stdout}\n{rh.stderr}")

    # Selfhost archive rejection
    rs = run_cmd([str(archive_exe), str(entry_path), str(case_dir / "out.huab")], case_dir)
    combined = rs.stdout + "\n" + rs.stderr
    rejected = rs.returncode != 0 or '"status":"error"' in rs.stdout or '"status": "error"' in rs.stdout
    if not rejected or expected_code not in combined:
        raise AssertionError(f"[neg:{name}] selfhost archive expected {expected_code}, got rc={rs.returncode}:\n{combined}")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--sdk", default="huaBin", help="Path to huaBin SDK directory")
    args = parser.parse_args()

    sdk = Path(args.sdk)
    if not sdk.is_absolute():
        sdk = ROOT / sdk
    hua_exe = sdk / "bin" / "hua.exe"
    archive_exe = sdk / "lib" / "compiler" / "hua-archive.exe"
    generator_exe = sdk / "lib" / "compiler" / "hua-generator.exe"
    clang_exe = sdk / "toolchain" / "windows-x86_64" / "bin" / "clang++.exe"

    t0 = time.perf_counter()
    tmp_root = Path(tempfile.mkdtemp(prefix="hua_const_attr_"))
    try:
        # 1. const folding comprehensive positive case (top-level + local + all ops + short-circuit)
        verify_4_paths(
            "const_folding_all",
            {
                "main.hua": """
const BASE = 10
const DERIVED = BASE * 3 + 4 - 2
const NEG = -DERIVED
const MIN_I = -9223372036854775807 - 1
const DIV_F = 7 / 2
const PROMOTED float = 5
const FLOOR_D = -7 // 3
const REM_D = -7 % 3
const POW_I = 2 ** 10
const POW_NEG = 2.0 ** -2.0
const BITS = ((0xF0 & 0x3C) | 0x03) ^ 0x05
const SHIFT = (1 << 4) >> 2
const INV = ~0
const GREET = "hello" + " " + "hua"
const CMP = (BASE < DERIVED) && ("a" < "b") && (PROMOTED == 5.0)
const SHORT_AND = false && (1 // 0 == 0)
const SHORT_OR = true || (1 // 0 == 0)
const MAYBE int? = nil
const _ = 1 + 2

fn compute() int {
    const LOCAL_A = BASE + 5
    const LOCAL_B = LOCAL_A * 2
    return LOCAL_B
}

fn main() {
    print(BASE, DERIVED, NEG)
    print(MIN_I)
    print(DIV_F, PROMOTED, FLOOR_D, REM_D)
    print(POW_I, POW_NEG, BITS, SHIFT, INV)
    print(GREET)
    print(CMP, SHORT_AND, SHORT_OR, is_none(MAYBE))
    print(compute())
}
""".lstrip(),
            },
            "main.hua",
            "10 32 -32\n-9223372036854775808\n3.5 5 -3 2\n1024 0.25 54 4 -1\nhello hua\ntrue false true true\n30\n",
            hua_exe,
            archive_exe,
            tmp_root,
        )

        # 2. @test + all attributes positive case (4 paths + `hua test`)
        attr_code = """
import std.test as t

@doc("Point structure")
@deprecated("use PointV2")
struct Point {
    x int
    y int
}

@inline
@doc("add helper")
fn add_vals(a int, b int) int {
    return a + b
}

@noinline
fn sub_vals(a int, b int) int {
    return a - b
}

@test
fn test_math_ok() {
    t.equal(add_vals(2, 3), 5)
    t.equal(sub_vals(9, 4), 5)
}

@test
fn test_result_ok() Result<void, string> {
    let p = Point{x: 3, y: 4}
    if p.x + p.y != 7 { return err("bad sum") }
    return ok()
}

@entry
fn main() {
    let p = Point{x: add_vals(1, 2), y: sub_vals(10, 6)}
    print(p.x, p.y)
}
""".lstrip()
        verify_4_paths(
            "attributes_and_test",
            {"main.hua": attr_code},
            "main.hua",
            "3 4\n",
            hua_exe,
            archive_exe,
            tmp_root,
        )
        # Also verify `hua test` runs the @test functions cleanly
        test_file = tmp_root / "attributes_and_test" / "main.hua"
        rt = run_cmd([str(hua_exe), "test", str(test_file)], test_file.parent)
        if rt.returncode != 0 or "PASS test_math_ok" not in rt.stdout or "PASS test_result_ok" not in rt.stdout:
            raise AssertionError(f"hua test failed (rc={rt.returncode}):\n{rt.stdout}\n{rt.stderr}")

        # 3. HUA-D010 exhaustive enum and bool match without wildcard (zero -Wreturn-type warnings)
        enum_code = """
enum Shape {
    Circle(int),
    Rect(int, int),
    Empty
}

fn area(s Shape) int {
    match s {
        Shape.Circle(r) => { return r * r * 3 }
        Shape.Rect(w, h) => { return w * h }
        Shape.Empty => { return 0 }
    }
}

fn flag_code(b bool) int {
    match b {
        true => { return 100 }
        false => { return 200 }
    }
}

fn main() {
    print(area(Shape.Circle(2)), area(Shape.Rect(3, 4)), area(Shape.Empty()), flag_code(true), flag_code(false))
}
""".lstrip()
        verify_4_paths(
            "d010_exhaustive_match",
            {"main.hua": enum_code},
            "main.hua",
            "12 12 0 100 200\n",
            hua_exe,
            archive_exe,
            tmp_root,
            expect_no_return_type_warning=True,
        )
        # Explicit Clang -Werror=return-type compile check on generated C++
        cpp_out = tmp_root / "d010_check.cpp"
        gen = run_cmd([str(generator_exe), "emit", str(tmp_root / "d010_exhaustive_match" / "main.hua"), str(cpp_out)], tmp_root)
        assert gen.returncode == 0 and json.loads(gen.stdout).get("status") == "ok", gen.stdout + gen.stderr
        cfg = clang_exe.with_name("x86_64-w64-windows-gnu.cfg")
        cc = run_cmd(
            [
                str(clang_exe),
                "--no-default-config",
                "--config=" + str(cfg),
                "-std=c++20",
                "-O2",
                "-DNDEBUG",
                "-DHUA_NATIVE_COUNT_STEPS=0",
                "-Wreturn-type",
                "-Werror=return-type",
                "-I",
                str(sdk / "include"),
                "-fsyntax-only",
                str(cpp_out),
            ],
            tmp_root,
        )
        if cc.returncode != 0:
            raise AssertionError(f"Clang -Werror=return-type failed:\n{cc.stderr}")

        # 4. Negative diagnostics (host + selfhost parity)
        verify_reject_both("const_call", "fn f() int { return 1 }\nconst X = f()\nfn main() {}\n", "E3007", hua_exe, archive_exe, tmp_root)
        verify_reject_both("const_non_const_var", "let a = 1\nconst X = a + 1\nfn main() {}\n", "E3007", hua_exe, archive_exe, tmp_root)
        verify_reject_both("const_div_zero", "const X = 1 // 0\nfn main() {}\n", "E4004", hua_exe, archive_exe, tmp_root)
        verify_reject_both("const_overflow", "const X = 9223372036854775807 + 1\nfn main() {}\n", "E4002", hua_exe, archive_exe, tmp_root)
        verify_reject_both("const_neg_int_pow", "const X = 2 ** -2\nfn main() {}\n", "E4005", hua_exe, archive_exe, tmp_root)
        verify_reject_both("const_type_mismatch", 'const X int = "abc"\nfn main() {}\n', "E3004", hua_exe, archive_exe, tmp_root)
        verify_reject_both("attr_unknown", "@bogus\nfn main() {}\n", "E2002", hua_exe, archive_exe, tmp_root)
        verify_reject_both("attr_test_params", "@test\nfn t(x int) {}\nfn main() {}\n", "E3004", hua_exe, archive_exe, tmp_root)
        verify_reject_both("attr_test_return", "@test\nfn t() int { return 1 }\nfn main() {}\n", "E3004", hua_exe, archive_exe, tmp_root)
        verify_reject_both("attr_test_async", "@test\nasync fn t() {}\nfn main() {}\n", "E3004", hua_exe, archive_exe, tmp_root)
        verify_reject_both("attr_test_local", "fn main() {\n    @test\n    fn inner() {}\n}\n", "E3004", hua_exe, archive_exe, tmp_root)
        verify_reject_both("attr_inline_conflict", "@inline\n@noinline\nfn f() {}\nfn main() {}\n", "E2002", hua_exe, archive_exe, tmp_root)
        verify_reject_both("attr_test_on_struct", "@test\nstruct S { x int }\nfn main() {}\n", "E2002", hua_exe, archive_exe, tmp_root)

        dt = round(time.perf_counter() - t0, 2)
        print(f"ALL selfhost const folding + @test/attributes + HUA-D010 tests PASSED ({dt}s)", flush=True)
        return 0
    finally:
        shutil.rmtree(tmp_root, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
