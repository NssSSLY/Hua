"""D024-D CLI contracts, with a relocated SDK and no dependency on an installed host."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


MIXED_RESULT = """import std.result as r
fn plus(n int) int { return n+1 }
fn describe(e int) string { return str(e) }
fn recover(e int) int { return e+10 }
fn main() {
    let good Result<int,int> = ok(2)
    let bad Result<int,int> = err(7)
    let mapped = r.map(good,plus)
    print(unwrap(mapped),unwrap_err(r.map_err(bad,describe)),r.unwrap_or_else(bad,recover))
    r.ignore(mapped)
}
"""


def verify(sdk):
    with tempfile.TemporaryDirectory(prefix="hua-cli-") as tmp:
        work = Path(tmp)
        home = work / "SDK 移动"
        host = home / "bin/hua.exe"
        host.parent.mkdir(parents=True)
        manifest = json.loads((sdk / "manifest.json").read_text(encoding="utf8"))
        # Only copy what doctor reads. No executable or driver from the test project.
        for rel, item in manifest["files"].items():
            if item["role"] in {"host","host_dependency","compiler_seed","formatter","documentation",
                                "cli_source","stdlib_source","release_driver","native_compiler"}:
                dest = home / rel
                dest.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(sdk / rel, dest)
        if "native_release" in manifest:
            for tool in ["clang++.exe","clang-23.exe","ld.lld.exe"]:
                rel = Path("toolchain/windows-x86_64/bin") / tool
                (home / rel).parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(sdk / rel, home / rel)
        config = home / "manifest.json"
        shutil.copyfile(sdk / config.name, config)
        project = work / "project"
        project.mkdir()
        env = os.environ.copy()
        env.pop("HUA_HOME",None)
        env.pop("HUA_BUILD_BACKEND", None)
        env["PATH"] = str(Path(env.get("SYSTEMROOT", "C:/Windows")) / "System32")
        env["TEST_SECRET"] = "must-never-be-disclosed"
        (project / "manifest.json").write_text("{}",encoding="utf8")
        (project / "cli_main.hua").write_text('fn main(){print("shadow")}', encoding="utf8")
        def cmd(*args, rc=0, override=None):
            child = env if override is None else dict(env,HUA_HOME=str(override))
            r = subprocess.run([host,*args],cwd=project,env=child,capture_output=True,
                               timeout=15,encoding="utf8")
            assert r.returncode == rc and (rc != 0 or not r.stderr), r
            assert env["TEST_SECRET"] not in r.stdout+r.stderr
            return r
        help_text = cmd("help").stdout
        assert help_text.startswith("Hua language\nUsage: hua version\n")
        assert cmd("--help").stdout == help_text
        assert cmd("version").stdout == cmd("--version").stdout == "\n".join(manifest["host_version"])+"\n"
        for args in ([],["unknown"],["--unknown"],["env","TEST_SECRET"],["doctor","run"],
                     ["version","extra"],["--help","extra"],["help","extra"],["env","HUA_HOME","extra"],
                     ["fmt"],["fmt","--bad","a.hua"],["fmt","--stdout","a.hua"],["fmt","a.txt"],
                     ["check"],["check","a.hua","b.hua"]):
            r = cmd(*args, rc=2)
            assert not r.stdout and r.stderr=="error[E0004]: invalid command arguments\n"+help_text, r
        assert cmd("env","HUA_HOME").stdout.strip()==str(home)
        assert cmd("env","HUA_EXE").stdout.strip()==str(host)
        assert cmd("env","HUA_HOME_SOURCE").stdout=="auto\n"
        assert cmd("env","HUA_HOME_SOURCE",override=home).stdout=="environment\n"
        assert cmd("env","HUA_PLATFORM").stdout.strip()==manifest["target"]
        assert Path(cmd("env","HUA_DOC").stdout.strip()).samefile(home/"doc/Hua参考手册.html")
        assert len(cmd("env").stdout.splitlines())==5
        assert "OK Hua SDK" in cmd("doctor").stdout
        src = project/"example.hua"
        src.write_text("import std.alg_integer as alg\nfn main(){print(alg.lower_bound([1,3,5],4))}\n",encoding="utf8")
        artifact = project / "relocated.huab"
        assert cmd("build", src, "-o", artifact).stdout == f"Built {artifact}\n"
        assert cmd("run", artifact).stdout == "2\n"
        assert cmd("run",src).stdout=="2\n"
        assert cmd("run",src,override=home).stdout=="2\n"
        assert "E5001" in cmd("run",src,override=project,rc=1).stderr
        assert "absolute" in cmd("doctor",override=".",rc=1).stderr
        assert "manifest" in cmd("doctor",override=project,rc=1).stderr
        seed = home/"lib/bootstrap/compiler.huab"
        output = project/"sample.huab"
        cmd("run",seed,"--execution-profile","compiler","--",src,output)
        assert cmd("run",output).stdout=="2\n"
        src.write_text(MIXED_RESULT, encoding="utf8")
        assert cmd("run", src).stdout == "3 7 17\n"
        cmd("run", seed, "--execution-profile", "compiler", "--", src, output)
        assert cmd("run", output).stdout == "3 7 17\n"
        # D024-D fmt & check contracts in relocated SDK without HUA_HOME.
        fmt_file = project / "fmt target.hua"
        fmt_raw = 'fn main(){\nlet x=1+2\nprint(x)\n}\n'
        fmt_exp = 'fn main() {\n    let x = 1 + 2\n    print(x)\n}\n'
        fmt_file.write_text(fmt_raw, encoding="utf8")
        assert cmd("fmt", fmt_file).stdout == fmt_exp
        assert "formatting needed" in cmd("fmt", "--check", fmt_file, rc=1).stderr
        assert fmt_file.read_text(encoding="utf8") == fmt_raw
        cmd("fmt", "--write", fmt_file)
        assert fmt_file.read_text(encoding="utf8") == fmt_exp
        cmd("fmt", "--check", fmt_file)
        assert cmd("check", fmt_file).stdout == "OK\n"
        assert cmd("check", output).stdout == "OK\n"
        warn_file = project / "warn_res.hua"
        warn_file.write_text("fn u() Result<void,int> { return ok() }\nfn main() {\n    let unused = u()\n    u()\n}\n", encoding="utf8")
        wres = subprocess.run([host, "check", warn_file], cwd=project, env=env, capture_output=True, timeout=15, encoding="utf8")
        assert wres.returncode == 0 and wres.stdout == "OK\n" and wres.stderr.count("warning[W3001]") == 2, wres
        err_file = project / "multi_err.hua"
        err_file.write_text('fn main() {\n    let bad int = "x"\n    print(bad)\n    print(missing_var)\n}\n', encoding="utf8")
        eres = cmd("check", err_file, rc=1)
        assert not eres.stdout and "error[E3004]" in eres.stderr and "error[E3001]" in eres.stderr, eres.stderr
        cli = home / "src/compiler/cli_main.hua"
        rebuilt = project / "selfhost-cli.huab"
        cmd("run", seed, "--execution-profile", "compiler", "--", cli, rebuilt)
        if "native_release" in manifest:
            native = project / "native-cli.huab"
            subprocess.run([home / "lib/compiler/hua-archive.exe", cli, native], cwd=project,
                           env=dict(env, HUA_HOME=str(home)), check=True, timeout=30, capture_output=True)
            assert native.read_bytes() == rebuilt.read_bytes()
        names = [name.removeprefix("std.") for name in manifest["source_modules"]]
        for name in ("help", "version", "env", "doctor"):
            # The host passes paths and their origin before user arguments.
            protocol = [host, home, "auto", "absolute", name]
            if name == "doctor":
                protocol.extend(names)
            expected = cmd(name).stdout
            for program in (cli, rebuilt):
                assert cmd("run", program, "--", *protocol).stdout == expected
        assert "disagrees" in cmd("doctor", override=sdk, rc=1).stderr
        # The embedded command must remain usable if its on-disk source is damaged.
        cli.write_text('fn main(){print("shadow")}', encoding="utf8")
        assert cmd("help").stdout == help_text
        assert "cli_main.hua" in cmd("doctor", rc=1).stderr
        shutil.copyfile(sdk / "src/compiler/cli_main.hua", cli)
        broken = dict(manifest)
        broken["source_modules"] = dict(manifest["source_modules"], **{"std.result": "../evil.hua"})
        config.write_text(json.dumps(broken), encoding="utf8")
        assert "registration" in cmd("doctor", rc=1).stderr
        shutil.copyfile(sdk / config.name, config)
        source = home/"src/std/alg_integer.hua"
        orig = source.read_bytes()
        source.write_bytes(b"!"+orig[1:])
        assert "SHA-256" in cmd("doctor",rc=1).stderr
        source.write_bytes(orig)
        config.write_text("{",encoding="utf8")
        assert "manifest" in cmd("doctor",rc=1).stderr
        assert "E5001" in cmd("check",src,rc=1).stderr
        config.unlink()
        assert cmd("help").stdout==help_text
        assert cmd("version").stdout.startswith("Hua ")
        assert "manifest" in cmd("doctor",rc=1).stderr
        assert "E5001" in cmd("check",src,rc=1).stderr
        print("D024-D SDK relocation, CLI, seed and negative cases passed")


if __name__=="__main__":
    verify(Path(sys.argv[1]).resolve())
