"""End-to-end verification for Module Group 4:
- Slice 1: Native ABI v2.1 (bytes_uninit zero-copy, []T slices, map[string]T dictionaries)
- Slice 2: Dynamic libpython runtime + `hua pkg bind python` automatic module/class/method/kwargs/buffer binding
- Slice 3: Clang AST `hua pkg bind cpp` automatic C/C++ header/namespace/class/overload/exception binding
- Compatibility with `hua pkg lock` / `hua pkg check`, `hua pkg bind --refresh`, and AST / VM / source-free HUAB
"""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

REPO = Path(__file__).resolve().parents[1]
HUA = REPO / "tests/build/hua.exe"
HUA_HOME = REPO / "huaBin"

PY_FIXTURE_MODULE = """\"\"\"Sample Python analytics package for automatic Hua introspection.\"\"\"

VERSION = "2.1.0"
MAX_BATCH = 64


def scale_scores(scores: list[int], factor: int = 2) -> list[int]:
    \"\"\"Scale integer scores by a factor.\"\"\"
    return [x * factor for x in scores]


def xor_buffer(data: bytes, mask: int) -> bytes:
    \"\"\"Return a memoryview-backed transformed buffer.\"\"\"
    out = bytearray(b ^ mask for b in data)
    return memoryview(out)


class Pipeline:
    \"\"\"Stateful text and numeric processing pipeline.\"\"\"

    def __init__(self, prefix: str, multiplier: int = 3):
        self.prefix = prefix
        self._mult = multiplier
        self._count = 0

    @property
    def count(self) -> int:
        return self._count

    def process(self, text: str) -> str:
        self._count += 1
        return f"{self.prefix}:{text}"

    def push_numbers(self, nums: list[float]) -> float:
        self._count += len(nums)
        return sum(nums) * float(self._mult)

    def fail_validation(self) -> int:
        raise ValueError("bad pipeline input")
"""

CPP_HEADER = """#pragma once
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace crypto_ext {

enum class Mode {
    Fast = 1,
    Strict = 2
};

struct Vec2 {
    int32_t x;
    int32_t y;
};

struct PacketHeader {
    uint8_t version;
    int32_t seq;
    double timestamp;
    Vec2 origin;
    uint8_t magic[4];
};

Vec2 add_vec2(Vec2 a, const Vec2& b);
PacketHeader advance_header(const PacketHeader& h, int32_t delta_seq, int32_t dx, int32_t dy);
int64_t inspect_header_ptr(const PacketHeader* h);

int64_t sum_weights(const std::vector<int64_t>& xs);
std::vector<uint8_t> transform_bytes(const std::vector<uint8_t>& data, int xor_key);
std::string join_tags(const std::vector<std::string>& tags, const std::string& sep);

class Vault {
    std::string owner_;
    int balance_;
public:
    Vault(const std::string& owner, int initial);
    explicit Vault(int initial);
    int deposit(int amount);
    std::string summary() const;
    PacketHeader stamp_packet(const PacketHeader& h) const;
    static int protocol_version();
};

} // namespace crypto_ext
"""

CPP_SOURCE = """#include "cipher_box.hpp"

namespace crypto_ext {

Vec2 add_vec2(Vec2 a, const Vec2& b) {
    return Vec2{a.x + b.x, a.y + b.y};
}

PacketHeader advance_header(const PacketHeader& h, int32_t delta_seq, int32_t dx, int32_t dy) {
    PacketHeader out = h;
    out.seq += delta_seq;
    out.timestamp += 1.5;
    out.origin.x += dx;
    out.origin.y += dy;
    out.magic[3] = static_cast<uint8_t>(out.magic[3] + 1);
    return out;
}

int64_t inspect_header_ptr(const PacketHeader* h) {
    if (!h) return -1;
    return static_cast<int64_t>(h->version) * 1000 + h->seq + h->origin.x + h->origin.y + h->magic[0];
}

int64_t sum_weights(const std::vector<int64_t>& xs) {
    int64_t s = 0;
    for (auto v : xs) s += v;
    return s;
}

std::vector<uint8_t> transform_bytes(const std::vector<uint8_t>& data, int xor_key) {
    std::vector<uint8_t> out(data.size());
    for (size_t i = 0; i < data.size(); ++i) {
        out[i] = static_cast<uint8_t>(data[i] ^ static_cast<uint8_t>(xor_key));
    }
    return out;
}

std::string join_tags(const std::vector<std::string>& tags, const std::string& sep) {
    std::string out;
    for (size_t i = 0; i < tags.size(); ++i) {
        if (i) out += sep;
        out += tags[i];
    }
    return out;
}

Vault::Vault(const std::string& owner, int initial) : owner_(owner), balance_(initial) {}
Vault::Vault(int initial) : owner_("anon"), balance_(initial) {}

int Vault::deposit(int amount) {
    if (amount < 0) throw std::invalid_argument("negative deposit");
    balance_ += amount;
    return balance_;
}

std::string Vault::summary() const {
    return owner_ + ":" + std::to_string(balance_);
}

PacketHeader Vault::stamp_packet(const PacketHeader& h) const {
    PacketHeader out = h;
    out.seq = balance_;
    return out;
}

int Vault::protocol_version() {
    return 2;
}

} // namespace crypto_ext
"""

HUA_APP = """import analytics as an
import py_math as pm
import python as py
import cipher_box as cb
import std.bytes as bytes
import std.error as err
import std.strings as strings
import std.test as test

fn main() {
    # 1. Bound Python stdlib `math` package (constants + C builtin callable)
    test.assert(pm.pi > 3.14 && pm.pi < 3.15, "math.pi constant")
    let root9 = unwrap(unwrap(pm.sqrt(unwrap(py.from_float(9.0)))).to_float())
    test.equal(root9, 3.0)

    # 2. Bound custom Python package (`analytics`)
    test.equal(an.VERSION, "2.1.0")
    test.equal(an.MAX_BATCH, 64)
    let scaled_def = unwrap(an.scale_scores([10, 20, 30]))
    test.equal(len(scaled_def), 3)
    test.equal(scaled_def[2], 60)

    let scaled_kw = unwrap(an.scale_scores_kw([10, 20], map[string]py.Object{"factor": unwrap(py.from_int(5))}))
    test.equal(len(scaled_kw), 2)
    test.equal(scaled_kw[1], 100)

    let xored_py = unwrap(an.xor_buffer(bytes.from_text("HUA"), 32))
    test.equal(unwrap(bytes.to_text(xored_py)), "hua")

    var pipe = unwrap(an.new_Pipeline("job"))
    defer pipe.close()
    test.equal(unwrap(pipe.process("alpha")), "job:alpha")
    test.equal(unwrap(pipe.push_numbers([1.5, 2.5])), 12.0)
    test.equal(unwrap(pipe.count()), 3)

    let py_fail = pipe.fail_validation()
    test.assert(is_err(py_fail), "expected Python ValueError")
    let py_e = unwrap_err(py_fail)
    test.equal(err.domain(py_e), "python")
    test.equal(err.code(py_e), "ValueError")
    test.assert(strings.contains(err.message(py_e), "bad pipeline input"), "python traceback message")

    # 3. Bound C++ header/library (`cipher_box`)
    test.equal(unwrap(cb.Mode_Fast()), 1)
    test.equal(unwrap(cb.Mode_Strict()), 2)
    test.equal(unwrap(cb.sum_weights([10, 20, 30, 40])), 100)
    test.equal(unwrap(cb.join_tags(["hua", "cpp", "py"], "-")), "hua-cpp-py")

    let xored_cpp = unwrap(cb.transform_bytes(bytes.from_text("abc"), 32))
    test.equal(unwrap(bytes.to_text(xored_cpp)), "ABC")

    test.equal(unwrap(cb.Vault_protocol_version()), 2)
    var v1 = unwrap(cb.new_Vault("alice", 100))
    test.equal(unwrap(v1.deposit(25)), 125)
    test.equal(unwrap(v1.summary()), "alice:125")

    var v2 = unwrap(cb.new_Vault_2(50))
    defer v2.close()
    test.equal(unwrap(v2.summary()), "anon:50")

    let cpp_fail = v1.deposit(-5)
    test.assert(is_err(cpp_fail), "expected C++ exception mapped to Result.Err")
    let cpp_e = unwrap_err(cpp_fail)
    test.equal(err.domain(cpp_e), "cipher_box")
    test.equal(err.code(cpp_e), "CppException")
    test.assert(strings.contains(err.message(cpp_e), "negative deposit"), "cpp exception message")

    unwrap(v1.close())
    let closed_res = v1.summary()
    test.assert(is_err(closed_res), "use-after-close must return error")
    test.equal(err.code(unwrap_err(closed_res)), "ClosedOrInvalidHandle")

    # 4. @repr(C) POD C-layout struct interop (`Vec2` + padded/nested/fixed-array `PacketHeader`)
    let p1 = cb.Vec2{x: i32(12), y: i32(-5)}
    let p2 = cb.Vec2{x: i32(8), y: i32(15)}
    test.equal(sizeof(p1), 8)
    test.equal(alignof(p1), 4)
    let p3 = unwrap(cb.add_vec2(p1, p2))
    test.equal(int(p3.x), 20)
    test.equal(int(p3.y), 10)

    let hdr = cb.PacketHeader{
        version: u8(2),
        seq: i32(100),
        timestamp: f64(10.25),
        origin: p3,
        magic: [u8(72), u8(85), u8(65), u8(1)]
    }
    test.equal(sizeof(hdr), 32)
    test.equal(alignof(hdr), 8)
    test.equal(unwrap(cb.inspect_header_ptr(hdr)), 2202)

    let hdr2 = unwrap(cb.advance_header(hdr, 7, -2, 5))
    test.equal(int(hdr2.version), 2)
    test.equal(int(hdr2.seq), 107)
    test.equal(float(hdr2.timestamp), 11.75)
    test.equal(int(hdr2.origin.x), 18)
    test.equal(int(hdr2.origin.y), 15)
    test.equal(int(hdr2.magic[3]), 2)

    let stamped = unwrap(v2.stamp_packet(hdr2))
    test.equal(int(stamped.seq), 50)

    # Pure Hua C-memory binary round-trip (`cstruct_bytes` + `cstruct_unpack`) & size mismatch error
    let raw_bytes = cstruct_bytes(hdr2)
    test.equal(bytes.len(raw_bytes), 32)
    let roundtrip = unwrap(cstruct_unpack(hdr, raw_bytes))
    test.equal(int(roundtrip.seq), 107)
    test.equal(int(roundtrip.origin.x), 18)
    test.equal(int(roundtrip.magic[2]), 65)

    let bad_unpack = cstruct_unpack(hdr, bytes.from_text("short"))
    test.assert(is_err(bad_unpack), "truncated CStruct bytes must return Err")
    test.equal(err.domain(unwrap_err(bad_unpack)), "cstruct")
    test.equal(err.code(unwrap_err(bad_unpack)), "SizeMismatch")

    print("STEP4_BIND_ECOSYSTEM_OK")
}
"""


def run(cmd, cwd, env, timeout=90):
    res = subprocess.run(cmd, cwd=cwd, env=env, capture_output=True, encoding="utf-8", timeout=timeout)
    assert res.returncode == 0, ("CMD FAILED:", cmd, res.returncode, res.stdout, res.stderr)
    return res.stdout.strip()


def main():
    env = dict(os.environ, HUA_HOME=str(HUA_HOME))
    with tempfile.TemporaryDirectory(prefix="hua-step4-bind-") as tmp:
        ws = Path(tmp)
        py_src_dir = ws / "py_lib"
        py_src_dir.mkdir()
        (py_src_dir / "analytics_pkg.py").write_text(PY_FIXTURE_MODULE, encoding="utf-8")

        cpp_src_dir = ws / "cpp_lib"
        cpp_src_dir.mkdir()
        (cpp_src_dir / "cipher_box.hpp").write_text(CPP_HEADER, encoding="utf-8")
        (cpp_src_dir / "cipher_box.cpp").write_text(CPP_SOURCE, encoding="utf-8")

        app_dir = ws / "app"
        app_dir.mkdir()

        # 1. Bind Python stdlib `math` with `--add` (auto-creates root hua.package.json + adds py_math & python)
        out1 = run([HUA, "pkg", "bind", "python", "math", "--python", sys.executable,
                    "-o", app_dir / "packages/py_math", "--add"], app_dir, env)
        print("PASS bind python stdlib (--add):", out1)

        # 2. Bind custom Python module `analytics_pkg` -> `analytics` with `--add`
        out2 = run([HUA, "pkg", "bind", "python", "analytics_pkg", "--name", "analytics",
                    "--python", sys.executable, "--sys-path", py_src_dir,
                    "-o", app_dir / "packages/analytics", "--add"], app_dir, env)
        print("PASS bind python custom package (--add):", out2)

        # 3. Bind C++ header + source `cipher_box.hpp` -> `cipher_box` with `--add`
        out3 = run([HUA, "pkg", "bind", "cpp", cpp_src_dir / "cipher_box.hpp",
                    "--source", cpp_src_dir / "cipher_box.cpp",
                    "-o", app_dir / "packages/cipher_box", "--add"], app_dir, env)
        print("PASS bind cpp library (--add):", out3)

        # 4. Verify `--add` produced a complete hua.package.json with all 4 deps, then write main.hua
        manifest_text = (app_dir / "hua.package.json").read_text(encoding="utf-8")
        for expected_dep in ('"python": "packages/python"',
                             '"py_math": "packages/py_math"',
                             '"analytics": "packages/analytics"',
                             '"cipher_box": "packages/cipher_box"'):
            assert expected_dep in manifest_text, (expected_dep, manifest_text)
        main_hua = app_dir / "main.hua"
        main_hua.write_text(HUA_APP, encoding="utf-8")

        # 5. Test `hua pkg bind --refresh` on both Python and C++ bound packages
        run([HUA, "pkg", "bind", "--refresh", app_dir / "packages/analytics"], app_dir, env)
        run([HUA, "pkg", "bind", "--refresh", app_dir / "packages/cipher_box"], app_dir, env)
        print("PASS hua pkg bind --refresh (python + cpp)")

        # 6. Test `hua pkg lock` and `hua pkg check` integration
        run([HUA, "pkg", "lock", app_dir], app_dir, env)
        run([HUA, "pkg", "check", app_dir], app_dir, env)
        print("PASS hua pkg lock & check on bound C++ and Python packages")

        # 7. Verify `hua check`, `hua interpret`, `hua run`, and source-free `.huab`
        assert run([HUA, "check", main_hua], app_dir, env) == "OK"
        print("PASS hua check")

        for mode in ("interpret", "run"):
            res = run([HUA, mode, main_hua], app_dir, env)
            assert res == "STEP4_BIND_ECOSYSTEM_OK", (mode, res)
            print(f"PASS hua {mode}: {res}")

        bundle_dir = ws / "bundle"
        (bundle_dir / "native/python").mkdir(parents=True)
        (bundle_dir / "native/cipher_box").mkdir(parents=True)
        shutil.copy2(app_dir / "packages/python/python_native.dll", bundle_dir / "native/python/python_native.dll")
        shutil.copy2(app_dir / "packages/cipher_box/cipher_box_native.dll", bundle_dir / "native/cipher_box/cipher_box_native.dll")
        huab = bundle_dir / "app.huab"
        run([HUA, "build", main_hua, "-o", huab], app_dir, env)
        main_hua.unlink()
        res = run([HUA, "run", huab], bundle_dir, env)
        assert res == "STEP4_BIND_ECOSYSTEM_OK", ("huab", res)
        print(f"PASS source-free HUAB: {res}")

        # 8. Negative compile-time checks for `@repr(C)` safety contract
        neg_cases = [
            ("bad_str.hua", "@repr(C)\nstruct Bad { s string }\nfn main() {}\n", "E3004"),
            ("bad_empty.hua", "@repr(C)\nstruct Empty {}\nfn main() {}\n", "E3004"),
            ("bad_nested.hua", "struct Plain { x i32 }\n@repr(C)\nstruct Outer { p Plain }\nfn main() {}\n", "E3004"),
            ("bad_sizeof.hua", "struct Plain { x i32 }\nfn main() {\n    let p = Plain{x: i32(1)}\n    print(sizeof(p))\n}\n", "E3004"),
            ("bad_fn_attr.hua", "@repr(C)\nfn foo() {}\nfn main() {}\n", "E2002"),
            ("bad_layout_arg.hua", "@repr(packed)\nstruct S { x i32 }\nfn main() {}\n", "E2002"),
        ]
        neg_dir = ws / "neg"
        neg_dir.mkdir()
        for fname, code, expected_code in neg_cases:
            f = neg_dir / fname
            f.write_text(code, encoding="utf-8")
            r = subprocess.run([HUA, "check", f], cwd=neg_dir, env=env, capture_output=True, encoding="utf-8", timeout=30)
            assert r.returncode != 0 and expected_code in r.stderr, (fname, expected_code, r.returncode, r.stderr)
        print("PASS 6 negative @repr(C) compile-time safety checks")

        # 9. Verify `selfhost/archive_main.hua` compiles `@repr(C)` + `sizeof`/`alignof` + `cstruct_*` to HUAB
        sh_src = neg_dir / "sh_repr_c.hua"
        sh_src.write_text(
            "@repr(C)\n"
            "struct Pair {\n"
            "    tag u8\n"
            "    val i64\n"
            "}\n"
            "fn main() {\n"
            "    let p = Pair{tag: u8(9), val: i64(123456789)}\n"
            "    let b = cstruct_bytes(p)\n"
            "    let p2 = unwrap(cstruct_unpack(Pair{tag: u8(0), val: i64(0)}, b))\n"
            "    print(sizeof(p), alignof(p), int(p2.tag), int(p2.val))\n"
            "}\n",
            encoding="utf-8",
        )
        sh_huab = neg_dir / "sh_repr_c.huab"
        # Building the selfhost compiler from source takes minutes (HUA-D036); reuse a prebuilt
        # compiler HUAB via HUA_SELFHOST_COMPILER_HUAB when provided, otherwise build one once.
        compiler_huab = os.environ.get("HUA_SELFHOST_COMPILER_HUAB")
        if not compiler_huab or not Path(compiler_huab).is_file():
            compiler_huab = ws / "selfhost_compiler.huab"
            run([HUA, "build", REPO / "selfhost/archive_main.hua", "-o", compiler_huab], REPO, env, timeout=600)
        sh_report = run([HUA, "run", compiler_huab, "--execution-profile", "compiler", "--", sh_src, sh_huab], REPO, env, timeout=120)
        assert '"status":"ok"' in sh_report.replace(" ", ""), sh_report
        sh_out = run([HUA, "run", sh_huab], neg_dir, env)
        assert sh_out == "16 8 9 123456789", sh_out
        print(f"PASS selfhost archive_main.hua @repr(C) HUAB execution: {sh_out}")

    print("ALL MODULE GROUP 4 EXTERNAL ECOSYSTEM CHECKS PASSED")


if __name__ == "__main__":
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk", type=Path, help="Use only the installed Windows SDK and its bootstrap seed")
    options = parser.parse_args()
    if options.sdk:
        HUA_HOME = options.sdk.resolve(strict=True)
        HUA = HUA_HOME / "bin/hua.exe"
        seed = HUA_HOME / "lib/bootstrap/compiler.huab"
        assert HUA.is_file() and seed.is_file()
        os.environ["HUA_SELFHOST_COMPILER_HUAB"] = str(seed)
        os.environ.pop("HUA_PATH", None)
        os.environ["PATH"] = str(Path(os.environ["SystemRoot"]) / "System32")
    main()
