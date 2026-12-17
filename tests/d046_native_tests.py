"""D046: compare standalone native programs against source-free HUAB and golden traces."""
import argparse
from pathlib import Path
import os
import shutil
import subprocess
import tempfile

import p0_ownership_function_tests as functions
import stdlib_p1_tests as libraries


EXTRA = {
    "deferred": ("""fn main(){
 var k=2
 let f fn(int) -> void=fn(x int){ print(k,x) }
 defer f(k)
 k=6
 print(k)
}
""", "6\n2 2\n"),
    "global_read": ("""var count=1
fn main(){
 let f=fn() int {return count}
 count=5
 print(f())
}
""", "5\n"),
    "wrapped_file": ("""import std.file as file
struct Handler { f fn() -> int }
fn main(){
 let h=unwrap(file.open("in.txt","r"))
 let r=Handler{f:fn() int { return unwrap(file.tell(h)) }}
 clone(r)
}
""", None),
    "task_chain": ("""fn plus(n int) fn(int) -> int {
 return fn(x int) int { return n+x }
}
fn main(){
 let f=plus(10)
 let g=fn(x int) int { return f(x) }
 let child=spawn g(4)
 print(await child, f(3))
}
""", "14 13\n"),
    "recursive": ("""fn factory(base int) fn(int) -> int {
 fn down(n int) int {
  if n==0 { return base }
  return down(n-1)+1
 }
 return down
}
fn main(){ print(factory(3)(4)) }
""", "7\n"),
    "view": ("""import std.list as list
fn main(){
 var data=list.from_slice([1,2])
 let f=fn() int {return unwrap(list.get(data,0))}
 unwrap(list.set(data,0,9))
 print(f())
}
""", "9\n"),
    "order": ("""fn make(n int) fn(int) -> int {
 print("make",n)
 return fn(x int) int { print("run",x)
 return x+n }
}
fn arg() int { print("arg")
 return 5 }
fn main(){ print(make(3)(arg())) }
""", "make 3\narg\nrun 5\n8\n"),
    "rebind": ("""fn add(k int) fn(int) -> int { return fn(n int) int { return n+k } }
fn main(){
 var f fn(int) -> int=add(1)
 let old=f
 f=add(7)
 print(old(2),f(2))
}
""", "3 9\n"),
    "loop": ("""fn main(){
 for i in 0..3 {
  let f=fn() int { return i }
  print(f())
 }
}
""", "0\n1\n2\n"),
}


def verify(sdk, work, selected):
    host = sdk / "bin/hua.exe"
    env = dict(os.environ, HUA_HOME=str(sdk), HUA_RELEASE_CACHE=str(work / "cache"))
    sources = work / "source"
    shutil.copytree(libraries.FIXTURES, sources)
    (work / "events.txt").write_bytes(b"alpha\n\nbeta\ntail\n")
    (work / "in.txt").write_bytes(b"hello world")
    expected = {k: v for k, v in libraries.EXPECTED.items() if v is not None}
    for key in "fun void capture method nested map keepalive alias_task clone capture_file".split():
        (sources / (key + ".hua")).write_text(functions.examples[key], encoding="utf-8")
        expected[key] = functions.success.get(key)
    for key, (source, output) in EXTRA.items():
        (sources / (key + ".hua")).write_text(source, encoding="utf-8")
        expected[key] = output
    shutil.copyfile(libraries.FIXTURES.parents[2] / "examples/iter_group_result.hua", sources / "example.hua")
    expected["example"] = "info 2\nwarn 1\nerror 0\n"

    def run(*cmd, timeout=30, error=None, isolated=False):
        settings = dict(env, HUA_HOME=str(work / "no-sdk")) if isolated else env
        r = subprocess.run(cmd, cwd=work, env=settings, timeout=timeout,
                           capture_output=True, encoding="utf-8", errors="replace")
        assert r.returncode == int(bool(error)), (cmd, r.returncode, r.stdout, r.stderr)
        if error:
            assert error in r.stderr, (cmd, error, r.stderr)
        return r.stdout

    names = selected or list(expected)
    for key in names:
        assert key in expected, key
        src = sources / (key + ".hua")
        run(host, "build", src, "-o", work / (key + ".huab"))
        run(host, "build", "--release", src, "-o", work / (key + ".exe"), timeout=150)
        print("built", key, flush=True)

    sources.rename(work / "hidden")
    for key in names:
        error = "E4007" if key == "wrapped_file" else functions.dynamic.get(key)
        options = ["--execution-profile", "compiler"] if key == "pressure" else []
        vm = run(host, "run", work / (key + ".huab"), *options, isolated=True, error=error)
        native = run(work / (key + ".exe"), isolated=True, error=error)
        assert native == vm == (expected[key] or ""), (key, native, vm, expected[key])
        print("passed", key, flush=True)
    print(len(names), "native / HUAB pairs")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--sdk", type=Path, default=Path("huaBin"))
    parser.add_argument("cases", nargs="*")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="hua-d046-") as directory:
        verify(args.sdk.resolve(), Path(directory), args.cases)
