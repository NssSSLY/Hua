"""Exclusive moves and explicit, one-shot returns. Run against a staged Windows SDK."""
from pathlib import Path
import argparse
import os
import subprocess
import tempfile
import json
import p0_ownership_function_tests as p0

FILE = """import std.file as file
import std.task as task
import std.error as errors
"""
ROUND = FILE + """fn part(f file.File) int {
 print(unwrap(unwrap(file.read_line(f))))
 unwrap(file.give_back(f))
 print(errors.code(unwrap_err(file.tell(f))))
 return 7
}
fn main(){
 let f=unwrap(file.open("line.txt","r"))
 let t=spawn move part(f)
 print(errors.code(unwrap_err(task.take_file(t))))
 print(await t)
 print(errors.code(unwrap_err(task.take_connection(t))))
 let g=unwrap(task.take_file(t))
 print(unwrap(unwrap(file.read_line(g))))
 print(errors.code(unwrap_err(file.tell(f))),errors.code(unwrap_err(task.take_file(t))))
 unwrap(file.close(g))
}
"""
CHAIN = FILE + """fn leaf(f file.File) int {
 unwrap(file.give_back(f))
 return 7
}
fn middle(f file.File) int {
 let t=spawn move leaf(f)
 let n=await t
 let back=unwrap(task.take_file(t))
 unwrap(file.give_back(back))
 return n+1
}
fn main(){
 let f=unwrap(file.open("line.txt","r"))
 let t=spawn move middle(f)
 print(await t)
 let g=unwrap(task.take_file(t))
 print(unwrap(file.tell(g)))
 unwrap(file.close(g))
}
"""
FAIL = FILE + """fn worker(f file.File) int {
 unwrap(file.give_back(f))
 task.sleep(1000)
 return 2
}
fn main(){
 let f=unwrap(file.open("line.txt","r"))
 let t=spawn move worker(f)
 print(is_err(task.timeout(t,40)))
 print(errors.code(unwrap_err(task.take_file(t))))
}
"""
OTHER = FILE + """fn worker(f file.File) int {
 let g=unwrap(file.open("in.txt","r"))
 print(errors.code(unwrap_err(file.give_back(g))))
 unwrap(file.close(g))
 unwrap(file.close(f))
 return 9
}
fn main(){
 let f=unwrap(file.open("line.txt","r"))
 let t=spawn move worker(f)
 print(await t)
 print(errors.code(unwrap_err(task.take_file(t))))
}
"""
TCP = """import std.tcp as tcp
import std.task as task
import std.stream as stream
import std.bytes as bytes
import std.error as errors
fn relay(c tcp.Connection) int {
 unwrap(tcp.give_back(c))
 return 1
}
fn main(){
 let l=unwrap(tcp.listen("127.0.0.1",0,8))
 let c=unwrap(tcp.connect("127.0.0.1",unwrap(tcp.local_port(l)),3000))
 let s=unwrap(tcp.accept(l,3000,3000))
 let t=spawn move relay(s)
 print(await t)
 let g=unwrap(task.take_connection(t))
 unwrap(stream.write_all(unwrap(tcp.writer(c)),bytes.from_text("abc")))
 print(unwrap(bytes.to_text(unwrap(stream.read_exact(unwrap(tcp.reader(g)),3)))))
 print(errors.code(unwrap_err(tcp.close(s))),errors.code(unwrap_err(task.take_connection(t))))
 unwrap(tcp.close(g))
 unwrap(tcp.close(c))
 unwrap(tcp.close_listener(l))
}
"""
CASES = {
    "round": (ROUND, "not_joined\nfirst\nwrong_owner\n7\nnot_returned\nsecond\nwrong_owner not_returned\n"),
    "relay": (CHAIN, "8\n0\n"),
    "tcp_back": (TCP, "1\nabc\nwrong_owner not_returned\n"),
    "deadline": (FAIL, "true\nnot_returned\n"),
    "fault": (FAIL.replace("task.sleep(1000)", "unwrap(file.tell(f))"), "true\nnot_returned\n"),
    "err_result": (FAIL.replace(") int {", ") Result<int> {").replace(" task.sleep(1000)\n return 2", ' return err("bad")')
                       .replace("task.timeout(t,40)", "await t"), "true\nnot_returned\n"),
    "other": (OTHER, "wrong_owner\n9\nnot_returned\n"),
}
for key in "move line chain released tcp borrow writer twice closed failed cancel tcp_view".split():
    CASES[key] = (p0.examples[key], p0.success.get(key))


def verify(sdk, root, cases, release, bootstrap, host):
    env = dict(os.environ, HUA_HOME=str(sdk), HUA_RELEASE_CACHE=str(root / "cache"))
    (root / "in.txt").write_bytes(b"hello world")
    (root / "line.txt").write_bytes(b"first\nsecond\n")
    for name in cases:
        source, expected = CASES[name]
        path = root / (name + ".hua")
        path.write_text(source, encoding="utf8")
        code = p0.dynamic.get(name)

        def invoke(*args, execute=False, timeout=20):
            r = subprocess.run(args, cwd=root, env=env, timeout=timeout,
                               capture_output=True, encoding="utf8", errors="replace")
            if execute and code:
                assert r.returncode == 1 and code in r.stderr, (name, args, r.returncode, r.stdout, r.stderr)
            else:
                assert r.returncode == 0, (name, args, r.returncode, r.stdout, r.stderr)
                if execute:
                    assert r.stdout == expected, (name, args, r.stdout, expected)
            return r.stdout

        for route in ("interpret", "run"):
            invoke(host, route, path, execute=True)
        images = [path.with_suffix(".huab")]
        invoke(host, "build", path, "-o", images[0])
        if bootstrap:
            for compiler in (sdk / "lib/bootstrap/compiler.huab", sdk / "lib/compiler/hua-archive.exe"):
                image = root / (name + str(len(images)) + ".huab")
                prefix = [host, "run", compiler, "--execution-profile", "compiler", "--"] \
                    if compiler.suffix == ".huab" else [compiler]
                result = json.loads(invoke(*prefix, path, image, timeout=40))
                assert result["status"] == "ok", (name, result)
                images.append(image)
        if release:
            invoke(host, "build", "--release", path, "-o", path.with_suffix(".exe"), timeout=130)
        path.unlink()
        for image in images:
            if "give_back" in source:
                payload = bytearray(image.read_bytes())
                assert int.from_bytes(payload[8:12], "little") == 39
                payload[8:12] = (38).to_bytes(4, "little")
                downgraded = root / "downgraded.huab"
                downgraded.write_bytes(payload)
                rejected = subprocess.run([host, "check", downgraded], cwd=root, env=env,
                                          timeout=15, capture_output=True)
                assert rejected.returncode != 0 and b"E6002" in rejected.stderr, (name, rejected)
            invoke(host, "run", image, execute=True)
        if release:
            invoke(path.with_suffix(".exe"), execute=True)
        print("passed", name, flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--sdk", type=Path, default=Path("huaBin"))
    parser.add_argument("--host", type=Path)
    parser.add_argument("--release", action="store_true")
    parser.add_argument("--bootstrap", action="store_true")
    parser.add_argument("cases", nargs="*")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="hua-handoff-") as tmp:
        verify(args.sdk.resolve(), Path(tmp), args.cases or list(CASES), args.release,
               args.bootstrap, (args.host or args.sdk / "bin/hua.exe").resolve())
