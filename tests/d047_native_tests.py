"""D047: independent golden values, source-free HUAB, release EXE and an actual DLL."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile

CASES = {
    'padding': ("""import std.bytes as bytes
import std.error as errors

@repr(C)
struct Pair {
    z u8
    a i32
    y u16
}
@repr(C)
struct Other {
    z u8
    a u32
    y u16
}
@repr(C)
struct Packet {
    pos Pair
    flag bool
    data [3]u8
    value f64
}
fn main() {
    let p = Pair{z:u8(9), a:i32(-2), y:u16(258)}
    let c = cstruct_pack(p)
    let raw = cstruct_bytes(c)
    print(sizeof(p), alignof(p), type(c))
    print(bytes.to_ints(raw))
    let q = unwrap(cstruct_unpack(p, c))
    print(int(q.z), int(q.a), int(q.y))
    let bad = cstruct_unpack(Other{z:u8(0),a:u32(0),y:u16(0)}, c)
    let short = cstruct_unpack(p, bytes.from_text("short"))
    print(errors.domain(unwrap_err(bad)), errors.code(unwrap_err(bad)), errors.code(unwrap_err(short)))
    let msg = Packet{pos:p, flag:true, data:[u8(7),u8(8),u8(9)], value:f64(12.5)}
    var back = unwrap(cstruct_unpack(msg, cstruct_bytes(msg)))
    back.data[1] = u8(99)
    print(sizeof(msg), alignof(msg), int(back.pos.a), back.flag, int(back.data[1]), int(msg.data[1]), float(back.value))
    let ps [2]Pair = [p,q]
    print(sizeof(ps),alignof(ps),len(ps))
}
""", """12 4 CStruct
ok([9, 0, 0, 0, 254, 255, 255, 255, 2, 1, 0, 0])
9 -2 258
cstruct LayoutHashMismatch SizeMismatch
24 8 -2 true 99 8 12.5
24 4 2
"""),
    'nested': ("""import std.error as errors
@repr(C)
struct I { a i32 }
@repr(C)
struct F { a f32 }
@repr(C)
struct A { v [2]I }
@repr(C)
struct B { v [2]F }
@repr(C)
struct Matrix { rows [2][2]I }
fn main() {
    let i = I{a:i32(7)}
    let f = F{a:f32(3.5)}
    let a = A{v:[i,i]}
    let b = B{v:[f,f]}
    let packed = cstruct_pack(a)
    let res = cstruct_unpack(b,packed)
    print(is_err(res))
    if is_err(res) { print(errors.code(unwrap_err(res))) }
    let back = unwrap(cstruct_unpack(a,packed))
    print(int(back.v[1].a))
    let m = Matrix{rows:[[i,i],[i,i]]}
    let copy = unwrap(cstruct_unpack(m,cstruct_bytes(m)))
    print(sizeof(copy.rows),alignof(copy.rows),int(copy.rows[1][1].a))
}
""", "true\nLayoutHashMismatch\n7\n16 4 7\n"),
    'scalars': ("""@repr(C)
struct Numbers {
    a i8
    b i16
    c i32
    d i64
    e u8
    f u16
    g u32
    h u64
    i byte
    j isize
    k usize
    l f32
    m f64
    n int
    o float
    p bool
}
fn main() {
    let v=Numbers{a:i8(-1),b:i16(-2),c:i32(-3),d:i64(-4),e:u8(5),f:u16(6),g:u32(7),h:u64(8),i:byte(9),j:isize(-10),k:usize(11),l:f32(12.5),m:f64(13.5),n:14,o:15.5,p:true}
    let b=unwrap(cstruct_unpack(v,cstruct_pack(v)))
    print(int(b.a),int(b.b),int(b.c),int(b.d),int(b.e),int(b.f),int(b.g),int(b.h),int(b.i),int(b.j),int(b.k),float(b.l),float(b.m),b.n,b.o,b.p)
}
""", "-1 -2 -3 -4 5 6 7 8 9 -10 11 12.5 13.5 14 15.5 true\n"),
    'binding': ("""import vectors as v
fn main() {
    let a = v.Vec{x:i32(-3),y:i32(5)}
    let h = v.Header{tag:u8(4), pt:a, data:[u8(2),u8(3)]}
    let b = unwrap(v.shift(h))
    print(sizeof(b), alignof(b), int(b.tag), int(b.pt.x), int(b.pt.y), int(b.data[1]))
}
""", "16 4 4 -2 5 8\n"),
}
HEADER = """#pragma once
#include <cstdint>
struct Vec { int32_t x; int32_t y; };
struct Header { uint8_t tag; Vec pt; uint8_t data[2]; };
Header shift(const Header& h);
"""
SOURCE = """#include "vectors.hpp"
Header shift(const Header& h) {
    auto out = h;
    out.pt.x += 1;
    out.data[1] += 5;
    return out;
}
"""
INVALID = {
    'string': 's string', 'empty': '', 'slice': 'v []i32', 'optional': 'v i32?',
    'zero': 'v [0]i32', 'cycle': 'v [2]Bad', 'plain': 'p Plain',
    'oversized': 'v [1000000][9]i64',
}


def verify(sdk, work):
    env = dict(os.environ, HUA_HOME=str(sdk), HUA_RELEASE_CACHE=str(work / 'cache'))
    host = sdk / 'bin/hua.exe'
    compiler = sdk / 'lib/compiler'
    seed = sdk / 'lib/bootstrap/compiler.huab'

    def run(*args, isolated=False, fail=False, timeout=40):
        settings = dict(env, HUA_HOME=str(work / 'uninstalled')) if isolated else env
        proc = subprocess.run(args, cwd=work, capture_output=True, timeout=timeout,
                              env=settings, encoding='utf-8', errors='replace')
        assert bool(proc.returncode) == fail, (args, proc.returncode, proc.stdout, proc.stderr)
        return proc.stdout + (proc.stderr if fail else '')

    for name, (code, expected) in CASES.items():
        folder = work / name
        folder.mkdir()
        src = folder / 'main.hua'
        src.write_text(code, encoding='utf-8')
        if name == 'binding':
            header = folder / 'vectors.hpp'
            header.write_text(HEADER, encoding='utf-8')
            header.with_suffix('.cpp').write_text(SOURCE, encoding='utf-8')
            run(host, 'pkg', 'bind', 'cpp', header, '--source', header.with_suffix('.cpp'),
                '-o', work / 'packages/vectors', '--add')
            src = src.rename(work / 'main.hua')
        for mode in ('interpret', 'run'):
            out = run(host, mode, src)
            assert out == expected, (name, mode, out, expected)
        paths = [work / (name + suffix + '.huab') for suffix in ('-host', '-seed', '-archive')]
        run(host, 'build', src, '-o', paths[0])
        for cmd, dest in (([host, 'run', seed, '--execution-profile', 'compiler', '--'], paths[1]),
                          ([compiler / 'hua-archive.exe'], paths[2])):
            receipt = json.loads(run(*cmd, src, dest, timeout=90))
            assert receipt['status'] == 'ok', receipt
        exe = work / (name + '.exe')
        run(host, 'build', '--release', src, '-o', exe, timeout=150)
        src.rename(folder / 'hidden.txt')
        if name == 'binding':
            (work / 'packages').rename(work / 'hidden-packages')
        for path in paths:
            out = run(host, 'run', path, isolated=True)
            assert out == expected, (path, out, expected)
        out = run(exe, isolated=True)
        assert out == expected, (name, out, expected)
        print('PASS', name, 'AST, VM, 3 HUAB, EXE', flush=True)

    # The binding case hides its dependencies to prove the executable is standalone.
    # Its project manifest must not participate in the independent rejection tests.
    (work / 'hua.package.json').rename(work / 'hidden-package.json')
    for name, field in INVALID.items():
        src = work / (name + '.hua')
        src.write_text('struct Plain { x int }\n@repr(C)\nstruct Bad { ' + field +
                       ' }\nfn main() { print("unreachable") }\n', encoding='utf-8')
        cpp = src.with_suffix('.cpp')
        out = json.loads(run(compiler / 'hua-generator.exe', 'emit', src, cpp))
        assert out['status'] == 'error' and 'E3004' in out['detail'] and not cpp.exists(), (name, out)
        exe = src.with_suffix('.exe')
        err = run(host, 'build', '--release', src, '-o', exe, fail=True)
        assert 'E3004' in err and not exe.exists(), (name, err)
        print('PASS reject', name, flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--sdk', type=Path, default=Path('huaBin'))
    with tempfile.TemporaryDirectory(prefix='hua-d047-') as tmp:
        verify(parser.parse_args().sdk.resolve(), Path(tmp))
