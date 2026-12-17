"""D024-B1/B2. Compare cold builds and alternating native executions on Windows."""
import argparse
import json
import os
from pathlib import Path
from statistics import median
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]
SOURCE = Path(__file__).with_suffix(".hua").resolve()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--suite", choices=("b1", "b2"), default="b1")
    ap.add_argument("--sdk", type=Path, default=ROOT / "huaBin")
    ap.add_argument("--report", type=Path, default=None)
    ap.add_argument("--baseline-sdk", type=Path, help="also build with a previous B1-capable SDK")
    args = ap.parse_args()
    if not args.report:
        args.report = ROOT / f"tests/build/d024-{args.suite}-perf.json"
    source = SOURCE.with_name(f"bench_d024_{args.suite}.hua")
    labels = ("scalar", "slice", "map", "defer", "wall")
    checksum = "32199 38582 38582 65538319040"
    if args.suite == "b2":
        labels = ("scalar", "local_struct", "local_return", "local_multi", "wall")
        checksum = "38582 38582 38582 38582"
    sdk = args.sdk.resolve()
    release = json.loads((sdk / "manifest.json").read_text("utf8"))["native_release"]
    cc = sdk / release["clang"]
    host = sdk / "bin/hua.exe"
    with tempfile.TemporaryDirectory(prefix=f"hua-{args.suite}-") as folder:
        work = Path(folder)
        env = dict(os.environ, HUA_HOME=str(sdk), HUA_RELEASE_CACHE=str(work / "cache"),
                   HUA_TRUST_RELEASE_CACHE="1")

        def invoke(cmd, timeout=60):
            start = time.perf_counter_ns()
            result = subprocess.run(cmd, cwd=work, env=env, capture_output=True,
                                    encoding="utf8", errors="replace", timeout=timeout)
            ms = (time.perf_counter_ns() - start) / 1e6
            if result.returncode:
                raise RuntimeError((cmd, result.stdout, result.stderr))
            return ms, result.stdout

        hua, cpp = work / "app.exe", work / "reference.exe"
        checked = work / "checked.exe"
        clang = [cc, "--no-default-config", "--config=" + str(cc.parent / "x86_64-w64-windows-gnu.cfg"),
                 "-std=c++20", "-O2", "-DNDEBUG", "-static", source.with_suffix(".cpp")]
        report = {"suite": args.suite, "clang": release["clang_version"], "build_ms": {}, "receipts": {}}
        for name, cmd in {
            "host_huab": [host, "build", source, "-o", work / "host.huab"],
            "hua_huab": [sdk / release["archive"], source, work / "self.huab"],
            "cpp": [*clang, "-o", cpp],
            "cpp_checked": [*clang, "-ftrapv", "-o", checked],
            "release": [host, "build", "--release", source, "-o", hua],
            "warm": [host, "build", "--release", source, "-o", work / "warm.exe"],
        }.items():
            ms, out = invoke(cmd, 180)
            report["build_ms"][name] = ms
            if name in ("release", "warm", "hua_huab"):
                receipt = json.loads(out)
                if receipt["status"] != "ok":
                    raise RuntimeError(receipt)
                report["receipts"][name] = {k: v for k, v in receipt.items()
                                            if k.endswith(("_calls", "_ms")) or k == "cache_status"}
        if hua.read_bytes() != (work / "warm.exe").read_bytes():
            raise ValueError("warm build differs")
        binaries = [("cpp", cpp), ("hua", hua), ("cpp_checked", checked)]
        if args.baseline_sdk:
            previous = args.baseline_sdk.resolve()
            original = work / "before.exe"
            env.update(HUA_HOME=str(previous), HUA_RELEASE_CACHE=str(work / "previous-cache"))
            ms, out = invoke([previous / "bin/hua.exe", "build", "--release", source, "-o", original], 180)
            if json.loads(out)["status"] != "ok":
                raise RuntimeError(out)
            report["build_ms"]["before"] = ms
            binaries.append(("before", original))
            env.update(HUA_HOME=str(sdk))
        timings = {key: [] for key, _ in binaries}
        for i in range(10):
            offset = i % len(binaries)
            for key, exe in binaries[offset:] + binaries[:offset]:
                wall, result = invoke([exe])
                check, elapsed = result.splitlines()
                if check != checksum or report.setdefault("checksum", check) != check:
                    raise ValueError((exe, check))
                if i:
                    timings[key].append(
                        [int(ns) / 1e6 for ns in elapsed.split()] + [wall])
        report["samples_ms"] = timings
        report["median_ms"] = {}
        for j, name in enumerate(labels):
            h, c, t = (median(row[j] for row in timings[key]) for key in ("hua", "cpp", "cpp_checked"))
            report["median_ms"][name] = dict(hua=h, cpp=c, cpp_checked=t, ratio=h / c)
            if "before" in timings:
                report["median_ms"][name]["before"] = median(row[j] for row in timings["before"])
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(report, indent=2) + "\n", encoding="utf8")
        del report["samples_ms"]
        print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
