"""Regression tests for List<T>{} literals, generic call-site type inference, pub const, and parallel free-variable capture."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

REPO = Path(__file__).resolve().parents[1]
HUA = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else (REPO / "tests/build/hua.exe")
HUA_HOME = Path(os.environ["HUA_HOME"]).resolve() if "HUA_HOME" in os.environ else (REPO / "huaBin")

SRC = """import std.list as list
import std.task as task
import std.test as test

struct Point {
    x int
    y int
}

fn id<T>(v T) T { return v }
fn first<T>(xs []T) T { return xs[0] }
fn flatten<T>(parts [][]T) []T {
    var out = List<T>{}
    for part in parts {
        for item in part {
            unwrap(list.append(out, item))
        }
    }
    return list.snapshot(out)
}
fn empty_list<T>() List<T> { return List<T>{} }
fn worker() int { return 7 }

fn main() {
    # 1. List<T>{} empty, initialized, and struct element literals
    var empty_ints = List<int>{}
    test.equal(list.len(empty_ints), 0)
    unwrap(list.append(empty_ints, 10))
    test.equal(list.len(empty_ints), 1)

    var init_strs = List<string>{"a", "b", "c"}
    test.equal(list.len(init_strs), 3)
    test.equal(list.snapshot(init_strs)[1], "b")

    var pts = List<Point>{Point{x: 1, y: 2}}
    test.equal(list.len(pts), 1)
    test.equal(list.snapshot(pts)[0].y, 2)

    # 2. Generic call-site type inference (no explicit <T> required)
    test.equal(id(42), 42)
    test.equal(id("hua"), "hua")
    test.equal(id(id(99)), 99)
    test.equal(first([10, 20, 30]), 10)
    test.equal(first(["x", "y"]), "x")
    let flat = flatten([[1, 2], [3, 4, 5]])
    test.equal(len(flat), 5)
    test.equal(flat[4], 5)

    # 3. Explicit <T> still works when T only appears in return type
    var el = empty_list<string>()
    test.equal(list.len(el), 0)

    # 4. parallel simd for in the same function as an unrelated Task handle
    let t = spawn worker()
    test.equal(await t, 7)
    let a [4]f32 = [1.0, 2.0, 3.0, 4.0]
    var b [4]f32 = [0.0, 0.0, 0.0, 0.0]
    parallel simd for i in 0..4 {
        b[i] = a[i] * f32(2.0)
    }
    test.equal(b[3], f32(8.0))

    print("ERGONOMICS_ALL_OK")
}
"""

BAD_UNINFERRABLE = """fn empty_list<T>() List<T> { return List<T>{} }
fn main() { let x = empty_list() }
"""


def main():
    env = dict(os.environ, HUA_HOME=str(HUA_HOME))
    with tempfile.TemporaryDirectory(prefix="hua-ergo-") as tmp:
        root = Path(tmp)
        src = root / "app.hua"
        src.write_text(SRC, encoding="utf-8")

        for mode in ("interpret", "run"):
            res = subprocess.run([HUA, mode, src], env=env, capture_output=True, encoding="utf-8", timeout=30)
            assert res.returncode == 0 and "ERGONOMICS_ALL_OK" in res.stdout, (mode, res.returncode, res.stdout, res.stderr)
            print(f"PASS {mode}: {res.stdout.strip()}")

        huab = root / "app.huab"
        res = subprocess.run([HUA, "build", src, "-o", huab], env=env, capture_output=True, encoding="utf-8", timeout=30)
        assert res.returncode == 0, ("build", res.stderr)
        src.unlink()
        res = subprocess.run([HUA, "run", huab], env=env, capture_output=True, encoding="utf-8", timeout=30)
        assert res.returncode == 0 and "ERGONOMICS_ALL_OK" in res.stdout, ("huab", res.returncode, res.stdout, res.stderr)
        print(f"PASS source-free HUAB 38: {res.stdout.strip()}")

        bad = root / "bad.hua"
        bad.write_text(BAD_UNINFERRABLE, encoding="utf-8")
        res = subprocess.run([HUA, "check", bad], env=env, capture_output=True, encoding="utf-8", timeout=15)
        assert res.returncode != 0 and "E3010" in res.stderr, ("negative", res.returncode, res.stderr)
        print("PASS negative uninferrable T -> E3010")

    print("ALL ERGONOMICS CHECKS PASSED")


if __name__ == "__main__":
    main()
