#!/usr/bin/env python3
"""Stage 1 verification (Step 3.1 + Step 3.2):
  1. std.stream.copy_n (max n bytes, early EOF, NEVER probes byte n+1, HUAB 40 gate + E6002 rejection)
  2. std.fs.temp_dir (atomic unique directory creation)
  3. std.bufio (ByteReader/ByteWriter interface, custom short-read/partial-write/retry/EOF streams, peek, read_line)
  4. std.fsx (Level 1 atomic_write_text/bytes + linear-time glob with ** and [a-z])
  5. std.jsonx (RFC 6901 pointer_get/set/remove, strict get_*_or / get_*_opt, RFC 7396 merge_patch, diff)
  6. hua gen json (semantic-model codegen, idempotence, nested round-trip, exact error path, tree vs Buffer direct bench)
"""
import argparse
import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

STAGE1_IO_PROGRAM = r'''import std.bufio as bufio
import std.buffer as buffer
import std.bytes as bytes
import std.error as error
import std.fs as fs
import std.fsx as fsx
import std.stream as stream
import std.test as test

# Custom ByteReader simulating 2-byte short reads + EOF
struct ShortReader {
    data Bytes
    pos int
    step int
}

pub fn ShortReader.read(max_bytes int) Result<Bytes?, error.Value> {
    let total = bytes.len(self.data)
    if self.pos >= total {
        return ok(nil)
    }
    var n = self.step
    if max_bytes < n { n = max_bytes }
    if self.pos + n > total { n = total - self.pos }
    let chunk = unwrap(bytes.slice(self.data, self.pos, self.pos + n))
    self.pos = self.pos + n
    return ok(chunk)
}

# Custom ByteWriter simulating partial write (max 3 bytes) + one transient failure before retry
struct FlakyWriter {
    out Buffer
    fail_once bool
    calls int
}

pub fn FlakyWriter.write(data Bytes) Result<int, error.Value> {
    self.calls = self.calls + 1
    if self.fail_once && self.calls == 2 {
        self.fail_once = false
        return err(unwrap(error.make("mock", "transient", "simulated transient write error")))
    }
    var n = bytes.len(data)
    if n > 3 { n = 3 }
    let part = unwrap(bytes.slice(data, 0, n))
    unwrap(buffer.append(self.out, part))
    return ok(n)
}

fn main() {
    # 1. std.stream.copy_n: exact limit WITHOUT probing byte n+1 + early EOF
    let src = stream.from_bytes(bytes.from_text("0123456789"))
    var dst_buf = buffer.new()
    let dst = stream.to_buffer(dst_buf)
    let copied = unwrap(stream.copy_n(dst, src, 4, 2))
    test.equal(copied, 4)
    test.equal(unwrap(buffer.text(dst_buf)), "0123")
    # Next byte MUST still be '4' (proves byte n+1 was NOT probed!)
    let rest = unwrap(stream.read_all(src, 64))
    test.equal(unwrap(bytes.to_text(rest)), "456789")

    # Early EOF returns actual count
    let src2 = stream.from_bytes(bytes.from_text("hi"))
    var dst_buf2 = buffer.new()
    let dst2 = stream.to_buffer(dst_buf2)
    test.equal(unwrap(stream.copy_n(dst2, src2, 100, 16)), 2)
    test.equal(unwrap(buffer.text(dst_buf2)), "hi")
    test.equal(unwrap(stream.copy_n(dst2, src2, 0, 16)), 0)
    test.assert(is_err(stream.copy_n(dst2, src2, -1, 16)), "negative n rejected")
    test.assert(is_err(stream.copy_n(dst2, src2, 1, 0)), "zero buf_size rejected")

    # 2. std.bufio with custom ShortReader (short reads + peek + read_line + EOF)
    var sr = ShortReader{data: bytes.from_text("alpha\r\nbeta\ngamma"), pos: 0, step: 2}
    var br = unwrap(bufio.new_reader(sr, 16))
    let pk = unwrap(br.peek(5))
    test.equal(unwrap(bytes.to_text(pk)), "alpha")
    test.equal(unwrap(unwrap(br.read_line(64))), "alpha")
    test.equal(unwrap(unwrap(br.read_line(64))), "beta")
    test.equal(unwrap(unwrap(br.read_line(64))), "gamma")
    test.assert(unwrap(br.read_line(64)) == nil, "EOF returns nil")

    # 3. std.bufio with StreamReader adapter
    let s_in = stream.from_bytes(bytes.from_text("line1\nline2\n"))
    var br2 = unwrap(bufio.new_stream_reader(s_in, 8))
    test.equal(unwrap(unwrap(br2.read_line(64))), "line1")
    test.equal(unwrap(unwrap(br2.read_line(64))), "line2")
    test.assert(unwrap(br2.read_line(64)) == nil, "stream EOF")

    # 4. std.bufio.BufWriter partial write + transient error + retry without duplicate bytes
    var out_buf = buffer.new()
    var fw = FlakyWriter{out: out_buf, fail_once: true, calls: 0}
    var bw = unwrap(bufio.new_writer(fw, 32))
    test.equal(unwrap(bw.write_str("ABCDEFGH")), 8)
    let first_flush = bw.flush()
    test.assert(is_err(first_flush), "first flush hits transient error after 3 bytes")
    test.equal(bw.buffered(), 5)
    unwrap(bw.flush())
    test.equal(bw.buffered(), 0)
    test.equal(unwrap(buffer.text(out_buf)), "ABCDEFGH")

    # 5. std.fs.temp_dir + std.fsx.atomic_write_text + std.fsx.glob
    let td = unwrap(fs.temp_dir("", "hua-s1-"))
    let sub = td + "/a/b"
    unwrap(fs.mkdir_all(sub))
    unwrap(fsx.atomic_write_text(td + "/root.txt", "v1"))
    unwrap(fsx.atomic_write_text(td + "/root.txt", "v2"))
    test.equal(unwrap(fs.read_text(td + "/root.txt")), "v2")
    unwrap(fsx.atomic_write_text(sub + "/item1.hua", "x"))
    unwrap(fsx.atomic_write_text(sub + "/item2.hua", "y"))
    unwrap(fsx.atomic_write_text(sub + "/skip.log", "z"))

    let hits = unwrap(fsx.glob(td, "**/item[1-2].hua", 100))
    test.equal(len(hits), 2)
    test.equal(hits[0], "a/b/item1.hua")
    test.equal(hits[1], "a/b/item2.hua")
    unwrap(fs.remove_all(td))

    print("STAGE1_IO_OK")
}
'''

STAGE1_JSONX_PROGRAM = r'''import std.error as error
import std.json as json
import std.jsonx as jsonx
import std.test as test

fn main() {
    let doc = unwrap(json.decode("{\"a/b\":1,\"m~n\":null,\"nested\":{\"port\":8080,\"name\":\"hua\"},\"arr\":[10,20]}"))

    # RFC 6901 pointer_get: root, ~1/~0 escapes, null vs missing, invalid pointer
    test.assert(unwrap(jsonx.pointer_get(doc, "")) != nil, "root pointer")
    test.equal(unwrap(json.as_int(unwrap(unwrap(jsonx.pointer_get(doc, "/a~1b"))))), 1)
    let null_found = unwrap(jsonx.pointer_get(doc, "/m~0n"))
    test.assert(null_found != nil && json.is_null(unwrap(null_found)), "null present")
    test.assert(unwrap(jsonx.pointer_get(doc, "/missing")) == nil, "missing is nil")
    test.equal(unwrap(json.as_int(unwrap(unwrap(jsonx.pointer_get(doc, "/arr/1"))))), 20)
    test.assert(is_err(jsonx.pointer_get(doc, "no_leading_slash")), "invalid pointer rejected")
    test.assert(is_err(jsonx.pointer_get(doc, "/bad~2escape")), "invalid tilde escape rejected")

    # pointer_set: update, append '-', reject missing parent, reject oob
    let d2 = unwrap(jsonx.pointer_set(doc, "/nested/port", unwrap(json.from(9090))))
    test.equal(unwrap(jsonx.get_int_or(d2, "/nested/port", 80)), 9090)
    let d3 = unwrap(jsonx.pointer_set(d2, "/arr/-", unwrap(json.from(30))))
    test.equal(unwrap(jsonx.get_int_or(d3, "/arr/2", 0)), 30)
    let miss_parent = jsonx.pointer_set(d3, "/no/such/key", unwrap(json.from(1)))
    test.assert(is_err(miss_parent) && error.code(unwrap_err(miss_parent)) == "path_not_found", "no auto parent")
    let oob = jsonx.pointer_set(d3, "/arr/9", unwrap(json.from(1)))
    test.assert(is_err(oob) && error.code(unwrap_err(oob)) == "index_out_of_bounds", "oob rejected")

    # pointer_remove: object key, array elem, reject root
    let d4 = unwrap(jsonx.pointer_remove(d3, "/arr/0"))
    test.equal(unwrap(jsonx.get_int_or(d4, "/arr/0", 0)), 20)
    test.assert(is_err(jsonx.pointer_remove(d4, "")), "cannot remove root")

    # Strict get_*_or / get_*_opt: default ONLY on missing/null, Err on type_mismatch or bad pointer
    test.equal(unwrap(jsonx.get_int_or(doc, "/missing", 42)), 42)
    test.equal(unwrap(jsonx.get_int_or(doc, "/m~0n", 42)), 42)
    let tm = jsonx.get_int_or(doc, "/nested/name", 42)
    test.assert(is_err(tm) && error.code(unwrap_err(tm)) == "type_mismatch", "type mismatch NOT swallowed")
    test.assert(is_err(jsonx.get_int_or(doc, "bad", 42)), "bad pointer NOT swallowed")
    test.assert(unwrap(jsonx.get_string_opt(doc, "/m~0n")) == nil, "opt null -> nil")
    test.equal(unwrap(unwrap(jsonx.get_string_opt(doc, "/nested/name"))), "hua")

    # RFC 7396 merge_patch: object delete on null + top-level null replaces whole doc
    let patch = unwrap(json.decode("{\"m~n\":null,\"nested\":{\"port\":443,\"tls\":true}}"))
    let merged = jsonx.merge_patch(doc, patch)
    test.assert(unwrap(jsonx.pointer_get(merged, "/m~0n")) == nil, "null deleted key")
    test.equal(unwrap(jsonx.get_int_or(merged, "/nested/port", 0)), 443)
    test.assert(unwrap(jsonx.get_bool_or(merged, "/nested/tls", false)), "added bool")
    let top_null = jsonx.merge_patch(doc, json.null())
    test.assert(json.is_null(top_null), "top-level null replaces entire doc")

    # diff
    let diffs = jsonx.diff(doc, merged)
    test.assert(len(diffs) == 3, "exact 3 diff entries")

    print("STAGE1_JSONX_OK")
}
'''

GEN_MODEL_SRC = r'''pub struct Item {
    sku string
    price int
}

pub struct Order {
    id int
    note string?
    items []Item
    meta map[string]string
}
'''

GEN_DRIVER_SRC = r'''import std.buffer as buffer
import std.error as error
import std.json as json
import std.time as time
import std.test as test
import models as m
import models_json as codec

fn main() {
    let orig = m.Order{
        id: 1001,
        note: "rush",
        items: [m.Item{sku: "A1", price: 150}, m.Item{sku: "B2", price: 299}],
        meta: map[string]string{"env": "prod", "region": "us"}
    }

    # 1. Tree round-trip
    let tree = codec.Order_to_json(orig)
    let tree_txt = unwrap(json.encode(tree))
    let decoded1 = unwrap(codec.Order_from_json(unwrap(json.decode(tree_txt))))
    test.equal(decoded1.id, 1001)
    test.equal(unwrap(decoded1.note), "rush")
    test.equal(len(decoded1.items), 2)
    test.equal(decoded1.items[1].price, 299)
    test.equal(unwrap(decoded1.meta["env"]), "prod")

    # 2. Direct Buffer write round-trip (zero intermediate Json tree)
    var b = buffer.new()
    codec.Order_write_json(orig, b)
    let direct_txt = unwrap(buffer.take_text(b))
    let decoded2 = unwrap(codec.Order_from_json(unwrap(json.decode(direct_txt))))
    test.equal(decoded2.id, 1001)
    test.equal(decoded2.items[0].sku, "A1")
    test.equal(unwrap(decoded2.meta["region"]), "us")

    # 3. Exact nested error path check (/items/1/price)
    let bad = unwrap(json.decode("{\"id\":1,\"items\":[{\"sku\":\"A\",\"price\":10},{\"sku\":\"B\",\"price\":\"oops\"}],\"meta\":{}}"))
    let bad_res = codec.Order_from_json(bad)
    test.assert(is_err(bad_res), "expected decode error")
    let e = unwrap_err(bad_res)
    test.equal(error.code(e), "type_mismatch")
    test.assert(error.message(e) == "expected int at /items/1/price", "exact pointer path: " + error.message(e))

    # 4. Real benchmark: Struct -> Json Tree -> Text vs Struct -> Buffer Direct (2000 iterations)
    let iters = 2000
    let t0 = time.monotonic_ns()
    var i = 0
    var len_tree = 0
    while i < iters {
        let s = unwrap(json.encode(codec.Order_to_json(orig)))
        len_tree = len_tree + len(s)
        i = i + 1
    }
    let tree_us = (time.monotonic_ns() - t0) // 1000

    let t1 = time.monotonic_ns()
    var j = 0
    var len_dir = 0
    while j < iters {
        var buf = buffer.new()
        codec.Order_write_json(orig, buf)
        let s = unwrap(buffer.take_text(buf))
        len_dir = len_dir + len(s)
        j = j + 1
    }
    let dir_us = (time.monotonic_ns() - t1) // 1000
    test.equal(len_tree, len_dir)

    print("STAGE1_GEN_OK", "tree_us=", tree_us, "direct_us=", dir_us)
}
'''


def run_cmd(cmd, env=None, cwd=None, timeout=120):
    p = subprocess.run(cmd, capture_output=True, encoding="utf-8", env=env, cwd=cwd, timeout=timeout)
    if p.returncode != 0:
        raise RuntimeError(f"Command failed ({p.returncode}): {cmd}\nSTDOUT:\n{p.stdout}\nSTDERR:\n{p.stderr}")
    return p.stdout


def stage_mini_sdk(tmp: Path) -> Path:
    mini = tmp / "mini_sdk"
    source_modules = {}
    files = {}
    for mod in ("bufio", "fsx", "jsonx"):
        src = ROOT / "std" / f"{mod}.hua"
        rel = f"src/std/{mod}.hua"
        dst = mini / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, dst)
        data = dst.read_bytes()
        source_modules[f"std.{mod}"] = rel
        files[rel] = {"bytes": len(data), "sha256": hashlib.sha256(data).hexdigest(), "role": "stdlib_source"}
    manifest = {"schema": "hua.sdk.v1", "source_modules": source_modules, "files": files}
    (mini / "manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    return mini


def huab_format(path: Path) -> int:
    data = path.read_bytes()
    assert data[:4] == b"HUAB"
    return struct.unpack("<I", data[8:12])[0]


def main():
    parser = argparse.ArgumentParser(description="Stage 1 (3.1 + 3.2) verification")
    parser.add_argument("hua", help="Path to hua executable")
    parser.add_argument("--sdk", default="", help="Optional installed SDK root")
    args = parser.parse_args()

    hua = Path(args.hua).resolve()
    sdk = Path(args.sdk).resolve() if args.sdk else None

    with tempfile.TemporaryDirectory(prefix="hua-stage1-") as td:
        tmp = Path(td)
        env = os.environ.copy()
        env["HUA_HOME"] = str(sdk if sdk else stage_mini_sdk(tmp))

        # 1. Stage 1 I/O + bufio + fsx + HUAB 40 gate
        io_src = tmp / "io_suite.hua"
        io_huab = tmp / "io_suite.huab"
        io_src.write_text(STAGE1_IO_PROGRAM, encoding="utf-8")
        assert run_cmd([str(hua), "interpret", str(io_src)], env=env).strip() == "STAGE1_IO_OK"
        assert run_cmd([str(hua), "run", str(io_src)], env=env).strip() == "STAGE1_IO_OK"
        run_cmd([str(hua), "build", str(io_src), "-o", str(io_huab)], env=env)
        fmt = huab_format(io_huab)
        assert fmt == 40, f"Expected HUAB 40 for copy_n/temp_dir, got {fmt}"
        assert run_cmd([str(hua), "run", str(io_huab)], env=env).strip() == "STAGE1_IO_OK"
        # Negative test: downgrade HUAB header to 39 -> must be rejected with E6002
        bad_huab = tmp / "downgraded_39.huab"
        raw = bytearray(io_huab.read_bytes())
        struct.pack_into("<I", raw, 8, 39)
        bad_huab.write_bytes(raw)
        rej = subprocess.run([str(hua), "check", str(bad_huab)], capture_output=True, text=True, env=env)
        assert rej.returncode != 0 and "E6002" in rej.stderr, (rej.returncode, rej.stderr)
        print("PASS 3.1 IO/bufio/fsx + HUAB 40 gate + E6002 negative")

        readonly = tmp / "readonly.hua"
        readonly.write_text(STAGE1_IO_PROGRAM.replace("var sr = ShortReader", "let sr = ShortReader"), encoding="utf-8")
        for backend in (["host", "hua"] if os.name == "nt" and sdk and (sdk / "bin/hua.exe") == hua else ["host"]):
            rejected = subprocess.run([hua, "build", readonly, "-o", tmp / "readonly.huab"],
                                      capture_output=True, encoding="utf-8", timeout=30,
                                      env=dict(env, HUA_BUILD_BACKEND=backend))
            assert rejected.returncode == 1 and "E3003" in rejected.stderr, rejected
            assert not (tmp / "readonly.huab").exists()
        print("PASS 3.1 readonly ByteReader rejected before execution")

        # 2. Stage 1 JSONX (RFC 6901 / RFC 7396 / diff)
        jx_src = tmp / "jsonx_suite.hua"
        jx_huab = tmp / "jsonx_suite.huab"
        jx_src.write_text(STAGE1_JSONX_PROGRAM, encoding="utf-8")
        assert run_cmd([str(hua), "interpret", str(jx_src)], env=env).strip() == "STAGE1_JSONX_OK"
        assert run_cmd([str(hua), "run", str(jx_src)], env=env).strip() == "STAGE1_JSONX_OK"
        run_cmd([str(hua), "build", str(jx_src), "-o", str(jx_huab)], env=env)
        assert huab_format(jx_huab) < 40, "Pure Hua jsonx should not bump HUAB to 40"
        assert run_cmd([str(hua), "run", str(jx_huab)], env=env).strip() == "STAGE1_JSONX_OK"
        print("PASS 3.2A jsonx (RFC 6901/7396/diff)")

        # 3. Stage 1 hua gen json (idempotence + nested roundtrip + exact error path + tree vs direct bench)
        gen_dir = tmp / "gen_app"
        gen_dir.mkdir()
        model_file = gen_dir / "models.hua"
        gen_file = gen_dir / "models_json.hua"
        driver_file = gen_dir / "main.hua"
        model_file.write_text(GEN_MODEL_SRC, encoding="utf-8")
        driver_file.write_text(GEN_DRIVER_SRC, encoding="utf-8")

        run_cmd([str(hua), "gen", "json", str(model_file), "-o", str(gen_file)], env=env)
        first_gen = gen_file.read_text(encoding="utf-8")
        run_cmd([str(hua), "gen", "json", str(model_file), "-o", str(gen_file)], env=env)
        assert gen_file.read_text(encoding="utf-8") == first_gen, "hua gen json must be idempotent"

        out_interp = run_cmd([str(hua), "interpret", str(driver_file), "--execution-profile", "compiler"], env=env).strip()
        assert out_interp.startswith("STAGE1_GEN_OK"), out_interp
        out_vm = run_cmd([str(hua), "run", str(driver_file), "--execution-profile", "compiler"], env=env).strip()
        assert out_vm.startswith("STAGE1_GEN_OK"), out_vm
        print(f"PASS 3.2B hua gen json ({out_vm})")

    print("Stage 1 (3.1 + 3.2) ALL TESTS OK")


if __name__ == "__main__":
    main()
