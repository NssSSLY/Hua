"""Step 1.4 CLI contract for source and source-free artifacts."""
import argparse
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = Path(__file__).with_name("cli_step1_4.hua")
EXPECTED = "std.cli 1.4 OK"


def run(command, work, env, timeout=40):
    result = subprocess.run(command, cwd=work, env=env, capture_output=True,
                            encoding="utf-8", timeout=timeout)
    assert result.returncode == 0, (command, result.returncode, result.stdout, result.stderr)
    return result.stdout.strip()


def check_user_args(invoke, work, env):
    # Exercise the process's actual argv and the application's explicit usage exit.
    assert run([*invoke, "--name", "中文 with space"], work, env) == "中文 with space"
    assert run([*invoke, "--help"], work, env).startswith("Usage: demo [options]")
    for argv, code in ((["--unknown"], "unknown_option"), (["--name", "--verbose"], "missing_value")):
        failure = subprocess.run([*invoke, *argv], cwd=work, env=env,
                                 capture_output=True, encoding="utf-8", timeout=40)
        assert failure.returncode == 2 and failure.stdout == "", failure
        assert "hua.cli.usage" in failure.stderr and f"cli.{code}" in failure.stderr, failure

def check_archive(path):
    magic, version = struct.unpack("<8sI", path.read_bytes()[:12])
    assert magic[:4] == b"HUAB" and version <= 37, (magic, version)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("hua", type=Path)
    parser.add_argument("--sdk", type=Path)
    parser.add_argument("--seed", action="store_true", help="Run the installed Hua archive compiler under the host VM")
    args = parser.parse_args()
    hua = args.hua.resolve()
    with tempfile.TemporaryDirectory(prefix="hua-cli-1p4-") as temp:
        work = Path(temp)
        sdk = args.sdk.resolve() if args.sdk else work / "sdk"
        if args.sdk is None:
            (sdk / "src/std").mkdir(parents=True)
            for module in ("cli", "sse"):
                shutil.copyfile(ROOT / f"std/{module}.hua", sdk / f"src/std/{module}.hua")
            shutil.copyfile(ROOT / "scripts/linux-sdk-manifest.json", sdk / "manifest.json")
        env = dict(os.environ, HUA_HOME=str(sdk))
        source = work / "app.hua"
        shutil.copyfile(FIXTURE, source)
        assert run([hua, "interpret", source], work, env) == EXPECTED
        print("PASS AST", flush=True)
        assert run([hua, "run", source], work, env) == EXPECTED
        check_user_args([hua, "run", source, "--"], work, env)
        print("PASS source VM and process argv", flush=True)
        archives = [work / "host.huab"]
        run([hua, "build", source, "-o", archives[0]], work, env)
        if args.sdk:
            archives.append(work / "selfhost.huab")
            if args.seed:
                generate = [hua, "run", sdk / "lib/bootstrap/compiler.huab",
                            "--execution-profile", "compiler", "--"]
            else:
                generate = [sdk / "lib/compiler/hua-archive.exe"]
            receipt = json.loads(run([*generate, source, archives[-1]], work, env, 600))
            assert receipt["status"] == "ok", receipt
        hidden = source.rename(source.with_suffix(".hidden"))
        for archive in archives:
            check_archive(archive)
            run([hua, "check", archive], work, env)
            without_sdk = {name: value for name, value in env.items() if name != "HUA_HOME"}
            assert run([hua, "run", archive], work, without_sdk) == EXPECTED
            check_user_args([hua, "run", archive, "--"], work, without_sdk)
            print(f"PASS source-free {archive.stem} HUAB", flush=True)
        hidden.rename(source)

        if args.sdk:
            exe = work / "app.exe"
            run([hua, "build", "--release", source, "-o", exe], work, env, 600)
            source.rename(hidden)
            assert run([exe], work, without_sdk) == EXPECTED
            check_user_args([exe], work, without_sdk)
            print("PASS standalone native release", flush=True)

        source.write_text(
            "import std.cli as cli\nimport std.sse as sse\n"
            "fn parse_cli(p cli.Parser) string { return unwrap(p.help([])) }\n"
            "fn feed_sse(p sse.Parser) bool { return is_err(sse.close(p)) }\n"
            "fn main() { print(\"both\") }\n", encoding="utf-8")
        assert run([hua, "run", source], work, env) == "both"
        source.write_text(
            "import std.cli as cli\n"
            "fn main() { let p = cli.Compiled{commands:[]} }\n", encoding="utf-8")
        private = subprocess.run([hua, "check", source], cwd=work, env=env,
                                 capture_output=True, encoding="utf-8", timeout=40)
        assert private.returncode != 0 and "no public export" in private.stderr, private.stderr
        print("PASS private implementation and coexistence with std.sse")


if __name__ == "__main__":
    main()
