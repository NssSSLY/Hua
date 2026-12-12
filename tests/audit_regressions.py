"""Regression probes for task aggregation, CSV boundaries and dynamic Python lookup."""
from pathlib import Path
import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
TASK = """import std.task as t
fn value(i int) int {
    t.sleep(15)
    if i == 7 { print("once") }
    return i
}
fn main() {
    let a = spawn value(7)
    let alias = a
    print(await t.all(a, alias))
    print(await t.all(a, a))
    let b = spawn value(1)
    let c = spawn value(2)
    let forward = t.all(b, c)
    let reverse = t.all(c, b)
    print(await forward, await reverse)
}
"""
FAIL = """import std.task as t
fn fail() int {
    let zero = 0
    return 1 // zero
}
fn slow() int { t.sleep(1000)
    return 1 }
fn main() {
    let left = spawn slow()
    let right = spawn fail()
    print(await t.all(left, right))
}
"""
CANCEL = """import std.task as t
fn slow() int { t.sleep(1000)
    return 1 }
fn main() {
    let a = spawn slow()
    let pair = t.all(a, a)
    t.cancel(a)
    print(await pair)
}
"""
CSV = r'''import std.csv as csv
import std.stream as stream
import std.bytes as bytes
import std.buffer as buffer
import std.error as error
import std.strings as strings
import std.test as test

fn record(raw string, limit int, expected string) {
    var r = unwrap(csv.new_reader(stream.from_bytes(bytes.from_text(raw)), ""))
    r.max_record_bytes = limit
    let row = unwrap(unwrap(csv.next_row(r)))
    test.equal(row[0], expected)
    unwrap(csv.close_reader(r))
}

fn oversized(raw string) {
    var r = unwrap(csv.new_reader(stream.from_bytes(bytes.from_text(raw)), ""))
    r.max_record_bytes = 3
    test.equal(error.code(unwrap_err(csv.next_row(r))), "limit")
    unwrap(csv.close_reader(r))
}

fn main() {
    record("ab", 3, "ab")
    record("abc", 3, "abc")
    record("abc\n", 3, "abc")
    record("abc\r\n", 3, "abc")
    record("abc\rnext", 3, "abc")
    record("a,b", 3, "a")
    record("\"a\"", 3, "a")
    record("林", 3, "林")
    record("\"a\nb\"", 5, "a\nb")
    oversized("abcd")
    oversized("ab,c")
    oversized("\"ab\"")
    oversized("\"ab\nc\"")
    let long = strings.repeat("x", 4095)
    var r = unwrap(csv.new_reader(stream.from_bytes(bytes.from_text(long + "\r\nend")), ""))
    r.max_record_bytes = 4095
    test.equal(unwrap(unwrap(csv.next_row(r)))[0], long)
    test.equal(unwrap(unwrap(csv.next_row(r)))[0], "end")
    test.equal(is_none(unwrap(csv.next_row(r))), true)
    unwrap(csv.close_reader(r))
    var buf = buffer.new()
    let w = stream.to_buffer(buf)
    for d in ["||", "\"", "\n", "\r", "林"] {
        let src = stream.from_bytes(bytes.from_text("x"))
        test.equal(error.code(unwrap_err(csv.new_reader(src, d))), "invalid_argument")
        unwrap(stream.close_reader(src))
        test.equal(error.code(unwrap_err(csv.write_row(w, ["a","b"], d))), "invalid_argument")
    }
    test.equal(buffer.len(buf), 0)
    unwrap(csv.write_row(w, ["a","b"], ";"))
    unwrap(stream.close_writer(w))
    test.equal(unwrap(buffer.text(buf)), "a;b\n")
    test.equal(csv.format_row(["a,b","z"], ""), "\"a,b\",z\n")
    print("CSV_OK")
}
'''
WINDOW = """import std.conc as conc
import std.file as file
import std.bytes as bytes
import std.task as task
import std.stream as stream
import std.test as test

fn consume(block Bytes) int {
    task.sleep(1)
    return bytes.len(block)
}
fn main() {
    test.equal(is_err(conc.next_range(1, 0, 0)), true)
    test.equal(is_err(conc.next_range(1, 1, -1)), true)
    test.equal(is_err(conc.next_range(1, 1, 2)), true)
    test.equal(is_none(unwrap(conc.next_range(0, 1, 0))), true)
    let last = unwrap(unwrap(conc.next_range(9223372036854775807, 16, 9223372036854775806)))
    test.equal(last.len(), 1)
    test.equal(len(unwrap(conc.window_ranges(257, 4))), 65)
    let f = unwrap(file.open("payload.bin", "r"))
    let input = unwrap(stream.from_file(f))
    var cursor = 0
    while cursor < 19 {
        let part = unwrap(unwrap(conc.next_range(1000000000, 8, cursor)))
        let block = unwrap(stream.read_exact(input, part.len() * 4096))
        let worker = spawn consume(block)
        test.equal(await worker, 32768)
        cursor = part.end
    }
    test.equal(cursor, 24)
    test.equal(unwrap(file.tell(f)), 98304)
    test.equal(unwrap(bytes.at(unwrap(stream.read_exact(input, 1)), 0)), 24)
    unwrap(stream.close_reader(input))
    unwrap(file.close(f))
    print("WINDOW_OK")
}
"""
PYTHON = """import python as py
fn main() {
    unwrap(py.init_auto())
    let mod = unwrap(py.import_module("lookup_fixture"))
    let saved = unwrap(py.getattr(mod, "scale"))
    let n = unwrap(py.from_int(3))
    let kw = map[string]py.Object{"x": n}
    print(unwrap(unwrap(py.call_module_fn("lookup_fixture", "scale", [n])).to_int()))
    print(unwrap(unwrap(py.call_module_fn_kw("lookup_fixture", "scale", [], kw)).to_int()))
    unwrap(py.setattr(mod, "scale", unwrap(py.getattr(mod, "replacement"))))
    print(unwrap(unwrap(py.call_module_fn("lookup_fixture", "scale", [n])).to_int()))
    print(unwrap(unwrap(py.call_module_fn_kw("lookup_fixture", "scale", [], kw)).to_int()))
    print(unwrap(unwrap(py.call(saved, [n])).to_int()))
    unwrap(py.call_module_fn("lookup_fixture", "restore", []))
    print(unwrap(unwrap(py.call_module_fn("lookup_fixture", "scale", [n])).to_int()))
}
"""


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("hua", type=Path)
    parser.add_argument("--sdk", type=Path, default=ROOT / "huaBin")
    parser.add_argument("--bridge", type=Path)
    args = parser.parse_args()
    exe = args.hua.resolve()
    env = dict(os.environ, HUA_HOME=str(args.sdk.resolve()))

    with tempfile.TemporaryDirectory(prefix="hua-audit-") as tmp:
        work = Path(tmp)
        source = work / "app.hua"
        archive = work / "app.huab"

        def run(cmd, *args, expected=None, error=None):
            proc = subprocess.run([exe, cmd, *args], cwd=work, env=env, timeout=10,
                                  capture_output=True, encoding="utf-8")
            assert proc.returncode == (1 if error else 0), (cmd, proc.stdout, proc.stderr)
            if error:
                assert error in proc.stderr, proc.stderr
            if expected is not None:
                assert proc.stdout == expected, (cmd, proc.stdout, expected)

        def check(name, program, expected=None, error=None):
            source.write_text(program, encoding="utf-8")
            run("interpret", source, expected=expected, error=error)
            run("run", source, expected=expected, error=error)
            run("build", source, "-o", archive)
            source.unlink()
            run("run", archive, expected=expected, error=error)
            print("PASS", name, "AST / VM / HUAB", flush=True)

        for workers in ("1", "2"):
            env["HUA_TASK_WORKERS"] = workers
            check("all-" + workers, TASK, "once\n[7, 7]\n[7, 7]\n[1, 2] [2, 1]\n")
        check("right-failure", FAIL, error="E4004")
        check("alias-failure", FAIL.replace("let left = spawn slow()", "").replace(
            "t.all(left, right)", "t.all(right, right)"), error="E4004")
        check("alias-cancel", CANCEL, error="E4101")
        check("csv", CSV, "CSV_OK\n")
        check("csv-invalid-format", 'import std.csv as csv\nfn main(){print(csv.format_row(["a","b"], "||"))}\n',
              error="delimiter")
        with (work / "payload.bin").open("wb") as payload:
            for i in range(4096):
                payload.write(bytes([i % 256]) * 4096)
        check("lazy windows", WINDOW, "WINDOW_OK\n")
        if args.bridge:
            pkg = work / "packages/python"
            shutil.copytree(ROOT / "packages/python", pkg)
            lib = args.bridge.resolve()
            shutil.copyfile(lib, pkg / lib.name)
            (work / "hua.package.json").write_text(json.dumps(dict(
                schema="hua.package.v1", name="audit", version="0.1.0",
                deps=dict(python="packages/python"))), encoding="utf-8")
            dest = work / "native/python"
            dest.mkdir(parents=True)
            shutil.copyfile(lib, dest / lib.name)
            (work / "lookup_fixture.py").write_text(
                "def scale(x): return x * 2\noriginal = scale\n"
                "def replacement(x): return x * 3\n"
                "def restore():\n    global scale\n    scale = original\n", encoding="utf-8")
            check("dynamic Python lookup", PYTHON.replace("unwrap(py.init_auto())",
                  "unwrap(py.init(" + json.dumps(sys.base_prefix) + "))\n    unwrap(py.add_path(" +
                  json.dumps(str(work)) + "))"), "6\n6\n9\n9\n6\n6\n")


if __name__ == "__main__":
    main()
