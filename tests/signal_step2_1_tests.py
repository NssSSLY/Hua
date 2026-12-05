"""Contract and real console/POSIX signal tests, confined to child processes."""
import argparse
import os
from pathlib import Path
import signal
import struct
import subprocess
import sys
import tempfile
import time


CASES = """
import std.signal as sig
import std.error as e
import std.task as t
import std.test as test

fn close_subscription(sub sig.Subscription) {
    unwrap(sig.close(sub))
}

fn listener() string? {
    let sub = unwrap(sig.subscribe(["SIGTERM"]))
    defer close_subscription(sub)
    return unwrap(sig.wait(sub, 3000))
}

fn quota(depth int) {
    if depth == 0 {
        test.equal(e.code(unwrap_err(sig.subscribe(["SIGTERM"]))),"limit")
        return
    }
    let sub = unwrap(sig.subscribe(["SIGTERM"]))
    defer close_subscription(sub)
    quota(depth-1)
}

fn sender() {
    for i in 0..1000 {
        if is_ok(sig.raise("SIGTERM")) { return }
        t.sleep(1)
    }
    test.assert(false,"sender did not find subscription")
}

fn main() {
    test.assert(len(sig.supported()) >= 3,"supported")
    test.equal(e.code(unwrap_err(sig.subscribe([]))),"invalid_argument")
    test.equal(e.code(unwrap_err(sig.subscribe(["SIGKILL"]))),"invalid_argument")
    test.equal(e.domain(unwrap_err(sig.raise("SIGTERM"))),"signal")
    test.equal(e.code(unwrap_err(sig.raise("SIGTERM"))),"unhandled")
    let a = unwrap(sig.subscribe(["SIGINT","SIGTERM","SIGINT"]))
    let b = unwrap(sig.subscribe(["SIGTERM"]))
    for i in 0..80 { unwrap(sig.raise("SIGINT")) }
    unwrap(sig.raise("SIGTERM"))
    for i in 0..64 { test.equal(unwrap(unwrap(sig.try_recv(a))),"SIGINT") }
    test.equal(unwrap(unwrap(sig.wait(a,0))),"SIGTERM")
    test.equal(unwrap(unwrap(sig.try_recv(b))),"SIGTERM")
    test.assert(is_none(unwrap(sig.wait(a,1))),"timeout")
    test.equal(e.code(unwrap_err(sig.wait(a,86400001))),"invalid_argument")
    unwrap(sig.close(a))
    unwrap(sig.close(a))
    test.equal(e.code(unwrap_err(sig.try_recv(a))),"closed")
    unwrap(sig.close(b))

    taskgroup {
        let child = spawn listener()
        let notifier = spawn sender()
        await notifier
        test.equal(unwrap(await child),"SIGTERM")
    }
    test.equal(e.code(unwrap_err(sig.raise("SIGTERM"))),"unhandled")
    quota(64)
    test.equal(e.code(unwrap_err(sig.raise("SIGTERM"))),"unhandled")
    print("std.signal OK")
}
"""

OS_CASE = """
import std.signal as sig
import std.fs as fs
import std.task as t
fn main() {
    let sub = unwrap(sig.subscribe(["SIGNAL_NAME"]))
    let alias = unwrap(sig.subscribe(["SIGNAL_NAME"]))
    unwrap(sig.close(alias))
    unwrap(fs.write_text("ready","yes"))
    let received = unwrap(unwrap(sig.wait(sub,WAIT_MS)))
    print(received)
    unwrap(sig.close(sub))
    unwrap(fs.write_text("received",received))
    unwrap(fs.write_text("closed","yes"))
    if RESTORE { t.sleep(8000) }
}
"""

CLONE_CASE = """
import std.signal as sig
fn main() {
    let sub = unwrap(sig.subscribe(["SIGTERM"]))
    let copy = clone(sub)
}
"""

SNAPSHOT_CASE = """
import std.signal as sig
fn use(sub sig.Subscription) {}
fn main() {
    let sub = unwrap(sig.subscribe(["SIGTERM"]))
    taskgroup { let journey = spawn use(sub) }
}
"""

CANCEL_CASE = """
import std.signal as sig
import std.fs as fs
import std.task as t
fn cleanup(sub sig.Subscription) {
    unwrap(sig.close(sub))
    unwrap(fs.write_text("clean","yes"))
}
fn listener() {
    let sub = unwrap(sig.subscribe(["SIGTERM"]))
    defer cleanup(sub)
    unwrap(fs.write_text("waiting","yes"))
    let result = sig.wait(sub,-1)
}
fn main() {
    taskgroup {
        let child = spawn listener()
        for i in 0..1000 {
            if is_ok(fs.read_text("waiting")) { break }
            t.sleep(1)
        }
        t.cancel(child)
        await child
    }
}
"""


def run(command, work, env, timeout=40):
    result = subprocess.run(command, cwd=work, env=env, capture_output=True,
                            encoding="utf-8", timeout=timeout)
    assert result.returncode == 0, (command, result.returncode, result.stdout, result.stderr)
    return result.stdout.strip()


def marker(path, child):
    end = time.monotonic() + 12
    while not path.exists():
        assert child.poll() is None, child.communicate()
        assert time.monotonic() < end, path
        time.sleep(0.01)


def os_case(hua, work, env):
    targets = [("SIGBREAK", signal.CTRL_BREAK_EVENT)] if os.name == "nt" else [
        ("SIGINT", signal.SIGINT), ("SIGTERM", signal.SIGTERM), ("SIGHUP", signal.SIGHUP)]
    cases = [(name, number, restore, "run", 8000) for name, number in targets
             for restore in ([False, True] if os.name == "nt" else [True])]
    # Exercise the synchronous non-task bridge with infinite wait (-1).
    first_name, first_number = targets[0]
    cases.append((first_name, first_number, False, "interpret", -1))
    for name, number, restore, mode, wait_ms in cases:
        with tempfile.TemporaryDirectory(dir=work) as root:
            cwd = Path(root)
            source = cwd / "application.hua"
            source.write_text(OS_CASE.replace("SIGNAL_NAME", name).replace(
                "RESTORE", str(restore).lower()).replace("WAIT_MS", str(wait_ms)), encoding="utf-8")
            with subprocess.Popen([hua, mode, source], cwd=cwd, env=env,
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                  creationflags=subprocess.CREATE_NEW_PROCESS_GROUP if os.name == "nt" else 0,
                                  encoding="utf-8") as child:
                try:
                    marker(cwd / "ready", child)
                    os.kill(child.pid, number)
                    if restore:
                        marker(cwd / "closed", child)
                        os.kill(child.pid, number)
                    out, err = child.communicate(timeout=12)
                    expected = 0
                    if restore:
                        expected = 0xC000013A if os.name == "nt" else -number
                    assert child.returncode == expected, (name, mode, wait_ms, child.returncode, out, err)
                    # The second signal can terminate the child before stdout is flushed.
                    if restore:
                        assert (cwd / "received").read_text(encoding="utf-8") == name, (out, err)
                    else:
                        assert out.strip() == name, (out, err)
                finally:
                    if child.poll() is None:
                        child.kill()
            suffix = " and handler restoration" if restore else (f" ({mode} wait={wait_ms})" if wait_ms < 0 else "")
            print(f"PASS real OS {name}{suffix}", flush=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("hua", type=Path)
    parser.add_argument("--sdk", type=Path)
    parser.add_argument("--console-child", action="store_true")
    args = parser.parse_args()
    hua = args.hua.resolve()
    env = dict(os.environ, HUA_TASK_WORKERS="1")
    with tempfile.TemporaryDirectory(prefix="hua-signal-") as temp:
        work = Path(temp)
        if args.console_child:
            os_case(hua, work, env)
            return
        if args.sdk:
            sdk = args.sdk.resolve()
            env["HUA_HOME"] = str(sdk)
        app = work / "signal.hua"
        app.write_text(CASES, encoding="utf-8")
        for mode in ("interpret","run"):
            assert run([hua, mode, app], work, env) == "std.signal OK"
            print(f"PASS {mode}", flush=True)
        archives = [work / "host.huab"]
        run([hua, "build", app, "-o", archives[0]], work, env)
        if args.sdk:
            archives.append(work / "selfhost.huab")
            if os.name == "nt":
                compiler = [sdk / "lib/compiler/hua-archive.exe"]
            else:
                bootstrap = Path(__file__).resolve().parents[1] / "huaBin/lib/bootstrap/compiler.huab"
                compiler = [hua, "run", bootstrap,
                            "--execution-profile", "compiler", "--"]
            run([*compiler, app, archives[1]], work, env, 600)
            release = work / ("release.exe" if os.name == "nt" else "release")
            run([hua, "build", "--release", app, "-o", release], work, env, 600)
        app.unlink()
        for archive in archives:
            payload = bytearray(archive.read_bytes())
            assert struct.unpack_from("<I",payload,8)[0] == 38
            assert run([hua, "run", archive], work, env) == "std.signal OK"
            struct.pack_into("<I",payload,8,37)
            downgraded = work / "downgraded.huab"
            downgraded.write_bytes(payload)
            result = subprocess.run([hua, "check", downgraded], cwd=work, env=env,
                                    capture_output=True, timeout=15)
            assert result.returncode and b"E6002" in result.stderr, result
            print(f"PASS source-free {archive.stem} HUAB 38 and downgrade rejection", flush=True)
        if args.sdk:
            assert run([release], work, env) == "std.signal OK"
            print("PASS standalone native release", flush=True)
        app.write_text(CLONE_CASE, encoding="utf-8")
        result = subprocess.run([hua, "check", app], cwd=work, env=env, capture_output=True, timeout=15)
        assert result.returncode and b"E3008" in result.stderr, result
        app.write_text(SNAPSHOT_CASE, encoding="utf-8")
        result = subprocess.run([hua, "check", app], cwd=work, env=env, capture_output=True, timeout=15)
        assert result.returncode and b"E4104" in result.stderr, result
        app.write_text(CANCEL_CASE, encoding="utf-8")
        result = subprocess.run([hua, "run", app], cwd=work, env=env, capture_output=True, timeout=15)
        assert (work / "clean").is_file(), result
        assert b"E4101" in result.stderr or result.returncode == 0, result
        print("PASS canceled waiter cleanup", flush=True)
        if os.name == "nt":
            result = subprocess.run([sys.executable, __file__, hua, "--console-child"],
                                    cwd=work, env=env, capture_output=True, encoding="utf-8",
                                    creationflags=subprocess.CREATE_NEW_CONSOLE, timeout=34)
            assert result.returncode == 0, (result.stdout,result.stderr)
            print(result.stdout.strip(), flush=True)
        else:
            os_case(hua, work, env)


if __name__ == "__main__":
    main()
