"""D002 / D046: host AST, VM, source-free HUAB and optional Hua compiler."""
import argparse
import json
from pathlib import Path
import sys
import subprocess

from three_path import Cases


examples={
"fun":"""fn add(n int) fn(int) -> int {
 return fn(x int) -> int { return x+n }
}
fn apply(f fn(int) -> int, n int) int { return f(n) }
fn inc(x int) int { return x+1 }
fn main() {
 let plus = add(7)
 let twice fn(int) -> int = fn(x int) int { return x*2 }
 print(plus(4), apply(inc, 1), apply(twice, 3), apply(fn(x int) int { return x-3 }, 10))
}
""",
"move":"""import std.file as file
import std.stream as stream
import std.bytes as bytes
import std.error as errors
fn consume(f file.File, n int) int {
 let r = unwrap(stream.from_file(f))
 let block = unwrap(stream.read_exact(r, n))
 unwrap(stream.close_reader(r))
 unwrap(file.close(f))
 unwrap(file.close(f))
 return bytes.len(block)
}
fn main() {
 let f = unwrap(file.open("in.txt","r"))
 let a = f
 let child = spawn move consume(f, 3)
 print(errors.code(unwrap_err(file.tell(a))), await child)
}
""",
"void":"""fn apply(f fn(int) -> void) { f(8) }
fn main() { apply(fn(x int) { print(x) }) }
""",
"capture":"""fn main() {
 var k = 1
 let f fn() -> int = fn() int { return k }
 k = 4
 print(f(), k)
}
"""}

extra={
"tcp":"""import std.tcp as tcp
import std.stream as stream
import std.bytes as bytes
import std.error as errors
fn receive(c tcp.Connection) string {
 let r = unwrap(tcp.reader(c))
 let chunk = unwrap(stream.read_exact(r,3))
 unwrap(tcp.close(c))
 return unwrap(bytes.to_text(chunk))
}
fn main(){
 let l=unwrap(tcp.listen("127.0.0.1",0,8))
 let c=unwrap(tcp.connect("127.0.0.1",unwrap(tcp.local_port(l)),3000))
 let s=unwrap(tcp.accept(l,3000,3000))
 let alias=s
 let child=spawn move receive(s)
 unwrap(stream.write_all(unwrap(tcp.writer(c)),bytes.from_text("abc")))
 print(errors.code(unwrap_err(tcp.close(alias))),await child)
 unwrap(tcp.close(c))
 unwrap(tcp.close_listener(l))
}
""",
"borrow":examples["move"].replace("let a = f","let a = f\n let r = unwrap(stream.from_file(a))"),
"line":"""import std.file as file
fn take(f file.File) string { return unwrap(unwrap(file.read_line(f))) }
fn main() {
 let f=unwrap(file.open("line.txt","r"))
 print(unwrap(unwrap(file.read_line(f))))
 let t=spawn move take(f)
 print(await t)
}
""",
"twice":examples['move'].replace(' print(errors.code',' let dup = spawn move consume(a,2)\n print(errors.code'),
"method":"""struct Handler {
 handle fn(int) -> int
}
fn build(y int) Handler {
 return Handler{handle:fn(x int) int { return y+x }}
}
fn main() {
 let h = build(4)
 print(h.handle(10))
}
""",
"map":"""import std.alg as alg
fn warp(f fn(int) -> int) []int {
 return alg.map([1,2,3],f)
}
fn main(){ print(warp(fn(x int) int { return x*3 })) }
""",
"nested":"""fn factory(n int) fn(int) -> fn(int) -> int {
 return fn(x int) fn(int) -> int {
  return fn(y int) int { return n+x+y }
 }
}
fn main(){ print(factory(2)(4)(8)) }
""",
"cancel":"""import std.file as file
import std.task as task
fn wait(f file.File) int {
 task.sleep(3000)
 return 2
}
fn main() {
 let f=unwrap(file.open("in.txt","r"))
 let t=spawn move wait(f)
 task.cancel(t)
 print(await t)
}
""",
"invalid":"""fn main(){
 let f fn(int) -> int = fn(x string) int { return len(x) }
 print(f(1))
}
""",
"badmove":examples["move"].replace("spawn move","spawn"),
"capture_file":"""import std.file as file
fn main() {
 let f=unwrap(file.open("in.txt","r"))
 let g=fn() int { return unwrap(file.tell(f)) }
 let child=spawn g()
 print(await child)
}
"""}

examples.update(extra)
examples["released"] = examples["borrow"].replace(
    " let child =", " unwrap(stream.close_reader(r))\n let child =")
examples["writer"] = examples["borrow"].replace('in.txt","r"', 'writer.txt","w"').replace(
    "stream.from_file(a)", "stream.to_file(a)")
examples["tcp_view"] = examples["tcp"].replace("let alias=s", "let alias=s\n let r=unwrap(tcp.reader(s))")
examples["closed"] = examples["move"].replace("let a = f", "let a = f\n unwrap(file.close(f))")
examples["nonowner"] = "fn value(x int) int {return x}\nfn main(){let n=3\n let t=spawn move value(n)}\n"
examples["temporary"] = examples["move"].replace('consume(f, 3)', 'consume(unwrap(file.open("in.txt","r")), 3)')
examples["keyword"] = "fn move(x int) int {return x}\nfn main(){let t=spawn move(3)\n print(await t)}\n"
examples["mut"] = "fn edit(x mut []int) int {return len(x)}\nfn main(){let g fn([]int) -> int = edit}\n"
examples["arity"] = "fn invoke(f fn(int) -> int) int {return f()}\nfn main(){}\n"
examples["clone"] = examples["capture_file"].split(" let child")[0] + " clone(g)\n}\n"
examples["chain"] = """import std.file as file
fn end(h file.File) int {return unwrap(file.tell(h))}
fn mid(h file.File) int {
 let t=spawn move end(h)
 return await t
}
fn main(){
 let h=unwrap(file.open("in.txt","r"))
 let t=spawn move mid(h)
 print(await t)
}
"""
examples["mut_sig"] = "fn bad(f fn(mut []int) -> int) {}\nfn main(){}\n"
examples["void_sig"] = "fn bad(f fn(void) -> int) {}\nfn main(){}\n"
examples["wrong"] = 'fn bad(f fn(int) -> int) int {return f("hi")}\nfn main(){}\n'
examples["alias_task"] = """fn main() {
 let n=3
 let g=fn(x int) int { return x+n }
 let t=spawn g(4)
 print(await t)
}
"""
examples["keepalive"] = """import std.gc as gc
fn factory(seed int) fn(int) -> int {
 let delta=seed+1
 return fn(x int) int {return x+delta}
}
fn main(){
 let f=factory(7)
 gc.collect()
 print(f(2))
}
"""
examples["failed"] = examples["move"].replace("consume(f, 3)", "consume(f, 200)")
success = {"keepalive": "10\n", "alias_task": "7\n", "fun": "11 2 6 7\n", "move": "wrong_owner 3\n", "released": "wrong_owner 3\n",
           "capture": "1 4\n", "void": "8\n", "line": "first\nsecond\n", "chain": "0\n",
           "method": "14\n", "nested": "14\n", "map": "[3, 6, 9]\n", "keyword": "3\n"}
dynamic = {"failed": "E4009", "borrow": "E4104", "writer": "E4104", "twice": "E4104", "closed": "E4104",
           "cancel": "E4101", "capture_file": "E4104", "clone": "E4007"}
static = {"mut_sig": "E3004", "void_sig": "E3004", "wrong": "E3004", "invalid": "E3004", "badmove": "E3008", "nonowner": "E3008", "temporary": "E3008",
          "mut": "E3004", "arity": "E3005"}
if sys.platform in ("win32", "linux"):
    success["tcp"] = "wrong_owner abc\n"
    dynamic["tcp_view"] = "E4104"


def compiled(c, key, compiler):
    source = c.source(examples[key])
    artifact = source.with_suffix(".huab")
    args = ["run", compiler, "--execution-profile", "compiler", "--"] if compiler.suffix == ".huab" else []
    if args:
        output, _ = c.run([*args, source, artifact], timeout=30)
    else:
        output = subprocess.check_output([compiler, source, artifact], cwd=c.base, timeout=30)
    result = json.loads(output)
    if key in static:
        assert result["status"] == "error" and static[key] in result["error"], (key, result)
        assert not artifact.exists()
        return
    assert result["status"] == "ok", (key, result)
    source.unlink()
    out, err = c.run(["run", artifact], int(key in dynamic), timeout=10)
    if key in dynamic:
        assert dynamic[key] in err, (key, err)
    else:
        assert out == success[key], (key, out)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("host")
    parser.add_argument("build")
    parser.add_argument("--generator", type=Path)
    parser.add_argument("--compiler", action="append", type=Path, default=[])
    args = parser.parse_args()
    with Cases(args.host, Path.cwd(), args.build, "hua-p0-") as c:
        (c.base / "in.txt").write_bytes(b"hello world")
        (c.base / "line.txt").write_bytes(b"first\nsecond\n")
        for key, output in success.items():
            c.same(examples[key], output)
        for key, code in dynamic.items():
            c.fails(examples[key], code)
        for key, code in static.items():
            c.static(examples[key], code)
        for compiler in args.compiler:
            for key in [*success, *dynamic, *static]:
                compiled(c, key, compiler.resolve())
        if args.generator:
            # The generator accepts both explicit handoff and ordinary callbacks.
            for key in ("move", "fun", "alias_task"):
                dest = c.base / ("release-" + key)
                dest.mkdir()
                response = subprocess.check_output(
                    [args.generator.resolve(), "emit-release", c.source(examples[key]), dest],
                    cwd=c.base, timeout=20)
                result = json.loads(response)
                assert result["status"] == "ok" and list(dest.glob("*.cpp")), (key, result)
        print(f"{len(success)+len(dynamic)+len(static)} cases, {c.checks} host checks, {len(args.compiler)} Hua compilers")


if __name__ == "__main__":
    main()
