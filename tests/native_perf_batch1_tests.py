#!/usr/bin/env python3
"""4-path parity and runtime diagnostic tests for Native Performance Batch 1:
1. Inline bitwise/shift/ipow + scalar runtime expansion + inline scalar call depth
2. std.list 100% inline (including 64-bit radix sort) + std.bytes.{len,at} + unwrap peephole fusion
3. Unpinned plain POD structs vs pinned RecordStorage structs
"""

from __future__ import annotations

import argparse
from pathlib import Path
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]


def run_cmd(cmd: list[str], timeout: int = 60) -> subprocess.CompletedProcess[str]:
    return subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", timeout=timeout)


POSITIVE_CASES: list[tuple[str, str, bool]] = [
    (
        "inline_record_and_proven_list_loops",
        """import std.list as list
struct Pair { x int
              y int }
fn step(p Pair, k int) Pair { return Pair{x:p.x+k,y:p.y-p.x} }
fn main() {
    var values = list.from_slice([7,8])
    var index = 0
    while index < 4 {
        unwrap(list.append(values,index))
        index += 1
    }
    index = 0
    var p = Pair{x:1,y:2}
    while index < 6 {
        let value = unwrap(list.get(values,index))
        unwrap(list.set(values,index,value+10))
        index += 1
    }
    p = step(p,unwrap(list.get(values,0)))
    print(p.x,p.y,list.snapshot(values))
}
""",
        False,
    ),
    (
        "typed_strings_and_short_storage",
        """import std.strings as s
async fn copy_text(value string) string { return value }
fn main() {
    let z = "中abcdefghijklmnopqrst"
    let y = "中abcdefghijklmnopqrs"
    print(s.len_bytes(z),s.len_bytes(y),s.is_empty(""),s.is_empty(y))
    print(s.contains(z,"中a"),s.index(z,"a"),s.last_index("中a中a","a"),s.index(z,"!"))
    print(s.index(z,""),s.last_index(z,""))
    print(s.trim(" \\t中 \\t"),s.trim_prefix(z,"中"),s.trim_suffix(z,"t"))
    print(s.trim_prefix(z,"!"),s.trim_suffix(z,"!"))
    print(s.split(",a,,",","),s.split("中x中","中"),s.split("中a",""),s.split("",","))
    var a = y
    let saved = a
    a += "t"
    print(a,saved,await copy_text(a),await copy_text(saved))
}
""",
        False,
    ),
    (
        "integer_text_map_keys",
        """import std.strings as s
import std.maps as maps
fn number(x int) int { print(x)
    return x }
fn main() {
    var m = map[string]int{"中42":7,"k-9223372036854775808":9}
    let key = "中" + s.format_int(number(42),10)
    print(unwrap(m[key]))
    let present = "中" + s.format_int(42,10)
    print(has(m,present),has(m,"中"+s.format_int(43,10)))
    let missing = "中" + s.format_int(number(43),10)
    print(maps.get_or(m,missing,number(12)))
    print(maps.get_or(m,"k"+s.format_int(-9223372036854775807-1,10),number(13)))
    let saved = "中"+s.format_int(42,10)
    print(saved,unwrap(m[saved]))
    print(m["中"+s.format_int(1,10)])
}
""",
        False,
    ),
    (
        "format_int_all_bases",
        """import std.strings as strings
fn traced(value int) int {
    print(value)
    return value
}
fn main() {
    let least = -9223372036854775807 - 1
    let greatest = 9223372036854775807
    for base in 2..=36 {
        print(strings.format_int(least, base), strings.format_int(greatest, base),
              strings.format_int(-5, base), strings.format_int(0, base))
    }
    print(strings.format_int(traced(255), traced(16)))
}
""",
        False,
    ),
    (
        "scalar_bitwise_shift_pow",
        """fn rec_sum(n int) int {
    if n <= 0 { return 0 }
    return n + rec_sum(n - 1)
}

fn main() {
    var x = 0x55aa
    x = x & 0xff0f
    x = x | 0x0030
    x = x ^ 0x1234
    x = x << 4
    x = x >> 2
    let inv = ~x
    let min_i64 = (-1) << 63
    let back_neg1 = min_i64 >> 63
    let p0 = 7 ** 0
    let p1 = 3 ** 12
    let p2 = (-2) ** 11
    let fd1 = (-7) // 3
    let fd2 = 7 // (-3)
    let fd3 = 19 // 3
    let md1 = (-7) % 3
    let md2 = 7 % (-3)
    let md3 = 19 % 3
    print(x, inv, min_i64 == (-9223372036854775807 - 1), back_neg1, p0, p1, p2, fd1, fd2, fd3, md1, md2, md3, rec_sum(50))
}
""",
        True,  # expect scalar runtime profile (< 1 MiB binary)
    ),
    (
        "list_all_inline_and_radix_sort",
        """import std.list as list
import std.bytes as bytes
import std.strings as strings

struct Pair {
    a int
    b int
}

var side = 0
fn next_idx() int {
    let cur = side
    side = side + 1
    return cur
}

fn main() {
    let empty []int = []
    var xs = list.from_slice(empty)
    print("res:", unwrap(list.reserve(xs, 16)))
    for i in 0..10 {
        unwrap(list.append(xs, (9 - i) * 3))
    }
    list.sort(xs)
    print("small0:", unwrap(list.get(xs, 0)), unwrap(list.get(xs, 9)))

    # Radix sort >= 256 with INT64_MIN, negatives, 0, duplicates, INT64_MAX
    var big = list.from_slice([9223372036854775807, -9223372036854775807 - 1, 0, -1, 1, -1000000, 1000000, 42, 42, -42])
    var state = 13579
    var k = 0
    while k < 600 {
        state = (state * 1103515245 + 12345) & 2147483647
        unwrap(list.append(big, state - 1073741824))
        k = k + 1
    }
    list.sort(big)
    let n = list.len(big)
    var mono = true
    for i in 1..n {
        if unwrap(list.get(big, i)) < unwrap(list.get(big, i - 1)) {
            mono = false
        }
    }
    print("big_sorted:", mono, unwrap(list.get(big, 0)) == (-9223372036854775807 - 1), unwrap(list.get(big, n - 1)) == 9223372036854775807)

    # All-equal radix fast path
    var same = list.from_slice(empty)
    for i in 0..300 {
        unwrap(list.append(same, -777))
    }
    list.sort(same)
    print("same_dedup:", list.dedup(same), list.len(same), unwrap(list.get(same, 0)))

    # Float & String sort + list ops + impure unwrap fusion fallback
    var fs = list.from_slice([3.5, -1.25, 0.0, -100.5, 2.0])
    list.sort(fs)
    print("fs:", unwrap(list.get(fs, 0)), unwrap(list.get(fs, 4)))

    var ss = list.from_slice(["delta", "alpha", "charlie", "alpha", "bravo"])
    list.sort(ss)
    let d_cnt = list.dedup(ss)
    list.reverse(ss)
    unwrap(list.swap(ss, 0, 3))
    unwrap(list.insert(ss, 1, "inserted"))
    let rem = unwrap(list.remove_at(ss, 2))
    print("ss:", d_cnt, rem, list.index_of(ss, "inserted"), list.contains(ss, "bravo"), strings.join(unwrap(list.slice(ss, 0, 3)), "|"))
    list.truncate(ss, 2)
    print("trunc:", list.len(ss), unwrap(list.get(ss, next_idx())), unwrap(list.get(ss, next_idx())))

    # Struct list contains / dedup
    var ps = list.from_slice([Pair{a:1,b:2}, Pair{a:1,b:2}, Pair{a:3,b:4}])
    print("ps:", list.contains(ps, Pair{a:3,b:4}), list.dedup(ps), list.len(ps))

    # Bytes len & at + unwrap fusion
    let raw = bytes.from_text("HuaNative!")
    print("bytes:", bytes.len(raw), unwrap(bytes.at(raw, 0)), unwrap(bytes.at(raw, 9)))
}
""",
        False,
    ),
    (
        "pod_vs_pinned_structs",
        """import std.list as list

# Unpinned trivial POD struct
struct Vec4 {
    x int
    y int
    z int
    w int
}

# Unpinned non-trivial struct (holds List<int>, needs capture_value/clone)
struct Bag {
    tag string
    items List<int>
}

# Pinned struct (passed by mut and mutated via Member assignment)
struct Counter {
    val int
}

fn step_vec(v Vec4, k int) Vec4 {
    return Vec4 { x: v.x + k, y: v.y + v.x, z: v.z - k, w: v.w ^ k }
}

fn bump(c mut Counter, delta int) {
    c.val += delta
}

fn main() {
    var v = Vec4 { x: 1, y: 2, z: 3, w: 4 }
    let v_orig = v
    v = step_vec(v, 10)
    let v_copy = clone(v)
    print("vec:", v_orig.x, v.x, v.y, v.z, v.w, v_copy.w)

    var xs = list.from_slice([10, 20])
    let imm_bag = Bag { tag: "ro", items: xs }
    let cloned_bag = clone(imm_bag)
    unwrap(list.append(xs, 30))
    print("bag:", imm_bag.tag, list.len(imm_bag.items), list.len(cloned_bag.items), list.len(xs))

    var c = Counter { val: 5 }
    c.val = 12
    bump(c, 8)
    print("counter:", c.val)
}
""",
        False,
    ),
]


NEGATIVE_RUNTIME_CASES: list[tuple[str, str, str]] = [
    ("guarded_list_short_fallback", """import std.list as list
fn main() {
    var values = list.from_slice([77])
    var index = 0
    while index < 2 {
        let value = unwrap(list.get(values,index))
        index += 1
    }
}
""", "E4009"),
    ("guarded_list_negative_fallback", """import std.list as list
fn main() {
    var values = list.from_slice([77,88])
    var index = -1
    while index < 2 {
        unwrap(list.set(values,index,1))
        index += 1
    }
}
""", "E4009"),
    ("inlined_leaf_overflow", """struct Pair { x int
              y int }
fn step(p Pair, k int) Pair { return Pair{x:p.x+k,y:p.y} }
fn main() { print(step(Pair{x:9223372036854775807,y:0},1).x) }
""", "E4002"),
    *[
        (f"format_int_base_{base}",
         f"import std.strings as strings\nfn main() {{ print(strings.format_int(1, {base})) }}\n",
         "E4003")
        for base in (1, 37, 4294967306)
    ],
    ("shl_overflow", "fn main() { let x = 1 << 63\n print(x) }\n", "E4002"),
    ("shl_bad_count_hi", "fn main() { let x = 1 << 64\n print(x) }\n", "E4005"),
    ("shl_bad_count_neg", "fn main() { let x = 1 << (-1)\n print(x) }\n", "E4005"),
    ("shr_bad_count_hi", "fn main() { let x = 1 >> 64\n print(x) }\n", "E4005"),
    ("ipow_neg_exp", "fn main() { var e = -2\n print(2 ** e) }\n", "E4005"),
    ("ipow_overflow", "fn main() { var e = 40\n print(3 ** e) }\n", "E4002"),
    ("scalar_depth_overflow", "fn deep(n int) int { if n <= 0 { return 0 }\n return 1 + deep(n - 1) }\nfn main() { print(deep(200)) }\n", "E4099"),
    ("list_get_unwrap_oob", "import std.list as list\nfn main() { var xs = list.from_slice([1, 2])\n print(unwrap(list.get(xs, 5))) }\n", "E4009"),
    ("bytes_at_unwrap_oob", "import std.bytes as bytes\nfn main() { let b = bytes.from_text(\"ab\")\n print(unwrap(bytes.at(b, 2))) }\n", "E4009"),
    ("list_truncate_neg", "import std.list as list\nfn main() { var xs = list.from_slice([1, 2])\n list.truncate(xs, -1) }\n", "E4003"),
]


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--sdk", default="huaBin")
    args = ap.parse_args()

    sdk = (ROOT / args.sdk).resolve()
    hua_exe = sdk / "bin/hua.exe"
    archive_exe = sdk / "lib/compiler/hua-archive.exe"
    t0 = time.perf_counter()

    with tempfile.TemporaryDirectory(prefix="hua-perf-b1-") as tmp:
        w = Path(tmp)
        for name, src, expect_scalar in POSITIVE_CASES:
            src_path = w / f"{name}.hua"
            huab_host = w / f"{name}.host.huab"
            huab_self = w / f"{name}.self.huab"
            exe_path = w / f"{name}.exe"
            src_path.write_text(src, encoding="utf-8")

            r1 = run_cmd([str(hua_exe), "run", str(src_path), "--execution-profile", "compiler"])
            assert r1.returncode == 0, f"{name} path1 failed:\n{r1.stderr}"

            b2 = run_cmd([str(hua_exe), "build", str(src_path), "-o", str(huab_host)])
            assert b2.returncode == 0, f"{name} host build failed:\n{b2.stderr}"
            r2 = run_cmd([str(hua_exe), "run", str(huab_host), "--execution-profile", "compiler"])
            assert r2.returncode == 0 and r2.stdout == r1.stdout, f"{name} path2 mismatch"

            b3 = run_cmd([str(archive_exe), str(src_path), str(huab_self)])
            assert b3.returncode == 0, f"{name} selfhost archive failed:\n{b3.stderr}"
            r3 = run_cmd([str(hua_exe), "run", str(huab_self), "--execution-profile", "compiler"])
            assert r3.returncode == 0 and r3.stdout == r1.stdout, f"{name} path3 mismatch"

            b4 = run_cmd([str(hua_exe), "build", "--release", str(src_path), "-o", str(exe_path)])
            assert b4.returncode == 0, f"{name} --release build failed:\n{b4.stdout}\n{b4.stderr}"
            if expect_scalar:
                sz = exe_path.stat().st_size
                assert sz < 1024 * 1024, f"Expected scalar profile (<1 MiB) for {name}, got {sz} bytes"
            r4 = run_cmd([str(exe_path)])
            assert r4.returncode == 0 and r4.stdout == r1.stdout, f"{name} path4 mismatch:\ngot:\n{r4.stdout}\nexpected:\n{r1.stdout}"
            print(f"  [PASS] {name} (4/4 paths, exe={exe_path.stat().st_size // 1024} KiB)")

        for name, src, code in NEGATIVE_RUNTIME_CASES:
            src_path = w / f"neg_{name}.hua"
            exe_path = w / f"neg_{name}.exe"
            src_path.write_text(src, encoding="utf-8")
            rv = run_cmd([str(hua_exe), "run", str(src_path)])
            assert rv.returncode != 0 and code in rv.stderr, f"{name} VM expected {code}, got rc={rv.returncode}:\n{rv.stderr}"
            bn = run_cmd([str(hua_exe), "build", "--release", str(src_path), "-o", str(exe_path)])
            assert bn.returncode == 0, f"{name} --release build failed:\n{bn.stderr}"
            rn = run_cmd([str(exe_path)])
            assert rn.returncode != 0 and code in rn.stderr, f"{name} Native expected {code}, got rc={rn.returncode}:\n{rn.stderr}"
        print(f"  [PASS] {len(NEGATIVE_RUNTIME_CASES)}/{len(NEGATIVE_RUNTIME_CASES)} negative runtime diagnostic parity checks")

    print(f"ALL NATIVE PERF BATCH 1 TESTS PASSED in {time.perf_counter() - t0:.2f}s")


if __name__ == "__main__":
    main()
