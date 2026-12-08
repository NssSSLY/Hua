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
    static int protocol_version();
};

} // namespace crypto_ext
"""

CPP_SOURCE = """#include "cipher_box.hpp"

namespace crypto_ext {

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

    print("STEP4_BIND_ECOSYSTEM_OK")
}
"""


def run(cmd, cwd, env):
    res = subprocess.run(cmd, cwd=cwd, env=env, capture_output=True, encoding="utf-8", timeout=90)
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

        # 1. Bind Python stdlib `math`
        out1 = run([HUA, "pkg", "bind", "python", "math", "--python", sys.executable,
                    "-o", app_dir / "packages/py_math"], app_dir, env)
        print("PASS bind python stdlib:", out1)

        # 2. Bind custom Python module `analytics_pkg` -> `analytics`
        out2 = run([HUA, "pkg", "bind", "python", "analytics_pkg", "--name", "analytics",
                    "--python", sys.executable, "--sys-path", py_src_dir,
                    "-o", app_dir / "packages/analytics"], app_dir, env)
        print("PASS bind python custom package:", out2)

        # 3. Bind C++ header + source `cipher_box.hpp` -> `cipher_box`
        out3 = run([HUA, "pkg", "bind", "cpp", cpp_src_dir / "cipher_box.hpp",
                    "--source", cpp_src_dir / "cipher_box.cpp",
                    "-o", app_dir / "packages/cipher_box"], app_dir, env)
        print("PASS bind cpp library:", out3)

        # 4. Write root hua.package.json & main.hua
        (app_dir / "hua.package.json").write_text(
            '{\n'
            '  "schema": "hua.package.v1",\n'
            '  "name": "demo_app",\n'
            '  "version": "0.1.0",\n'
            '  "deps": {\n'
            '    "python": "packages/python",\n'
            '    "py_math": "packages/py_math",\n'
            '    "analytics": "packages/analytics",\n'
            '    "cipher_box": "packages/cipher_box"\n'
            '  }\n'
            '}\n',
            encoding="utf-8",
        )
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

    print("ALL MODULE GROUP 4 EXTERNAL ECOSYSTEM CHECKS PASSED")


if __name__ == "__main__":
    main()
