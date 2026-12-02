"""Measure the full C3 workload serially with a 600-second stop on the first timeout."""
import argparse
import ctypes
from ctypes import wintypes
import hashlib
import json
import os
import shutil
from pathlib import Path
import statistics
import subprocess
import threading
import time


class MemoryCounters(ctypes.Structure):
    _fields_ = [
        ("size", wintypes.DWORD), ("faults", wintypes.DWORD),
        *[(name, ctypes.c_size_t) for name in ("peak", "working", "peak_paged", "paged",
                                              "peak_nonpaged", "nonpaged", "pagefile", "peak_pagefile")],
    ]


def run(output, label, command, env):
    peak = [0]
    stop = threading.Event()
    started = time.perf_counter()
    with (output / f"{label}.stdout").open("wb") as out, (output / f"{label}.stderr").open("wb") as err:
        child = subprocess.Popen(command, stdout=out, stderr=err, env=env)
        def read_peak():
            sample = MemoryCounters()
            sample.size = ctypes.sizeof(MemoryCounters)
            handle = wintypes.HANDLE(int(child._handle))
            while not stop.is_set():
                if ctypes.windll.psapi.GetProcessMemoryInfo(handle, ctypes.byref(sample), sample.size):
                    peak[0] = max(peak[0], sample.peak)
                stop.wait(0.25)
        sampler = threading.Thread(target=read_peak)
        sampler.start()
        try:
            status = child.wait(timeout=600)
        except subprocess.TimeoutExpired:
            child.kill()
            child.wait()
            raise SystemExit(f"{label} reached 600 seconds. Logs were saved in {output}.")
        finally:
            stop.set()
            sampler.join()
    seconds = time.perf_counter() - started
    if status:
        raise SystemExit(f"{label} exited with {status}. Logs were saved in {output}.")
    return seconds, round(peak[0] / (1024 * 1024), 2)


def digest(file):
    return hashlib.sha256(file.read_bytes()).hexdigest()


def phase_probe(root, work, host, entry, env, expected):
    driver = work / "phase-compiler"
    shutil.copytree(root / "selfhost", driver)
    markers = {
        "archive_main.hua": [
            ("let checked=types.analyze", "begin-analysis"),
            ("let emitted=bc.compile", "begin-bytecode"),
            ("let encoded=archive.encode", "begin-encoding"),
            ("let published=archive.publish", "begin-publication"),
            ("print(receipt)", "end-publication"),
        ],
        "types.hua": [
            ("let graph = modules.analyze_compiler", "begin-modules"),
            ("var units = map[string]modules.Unit{}", "end-modules"),
            ("let capabilities=flow.analyze", "begin-capabilities"),
            ("m.capabilities=capabilities.facts", "end-capabilities"),
        ],
        "bytecode.hua": [
            ("let c = lower.lower(model)?", "begin-lowering"),
            ("return generate_verified(c,model)\n}", "begin-instructions"),
        ],
    }
    for name, positions in markers.items():
        file = driver / name
        source = file.read_text(encoding="utf-8")
        for target, marker in positions:
            if marker == "begin-instructions":
                signature = source.index("pub fn compile(model")
                insertion = source.index(target, signature)
            else:
                assert source.count(target) == 1, (name, target)
                insertion = source.index(target)
            source = (source[:insertion] +
                      f'unwrap(profile_io.write_err("P1 {marker} "+str(profile_time.monotonic_ns())+"\\n"))\n    ' +
                      source[insertion:])
        file.write_text("import std.io as profile_io\nimport std.time as profile_time\n" + source,
                        encoding="utf-8")
    archive = work / "phase-driver.huab"
    run(work, "phase-driver-build", [host, "build", driver / "archive_main.hua", "-o", archive], env)
    output = work / "phase-compile.huab"
    command = [host, "run", archive, "--execution-profile", "compiler", "--report-budget", "--", entry, output]
    seconds, peak = run(work, "phase-compile", command, env)
    if digest(output) != expected:
        raise SystemExit("The instrumented compiler differs from the reference HUAB.")
    events = {}
    for line in (work / "phase-compile.stderr").read_text(encoding="utf-8").splitlines():
        if line.startswith("P1 "):
            _, name, timestamp = line.split()
            events[name] = int(timestamp)
    if len(events) != sum(map(len, markers.values())):
        raise SystemExit(f"Incomplete phase markers: {events}")
    periods = [
        ("modules", "begin-modules", "end-modules"),
        ("type_setup", "end-modules", "begin-capabilities"),
        ("capabilities", "begin-capabilities", "end-capabilities"),
        ("type_bodies", "end-capabilities", "begin-bytecode"),
        ("lowering", "begin-lowering", "begin-instructions"),
        ("instructions", "begin-instructions", "begin-encoding"),
        ("encoding", "begin-encoding", "begin-publication"),
        ("publication", "begin-publication", "end-publication"),
    ]
    result = {"seconds": round(seconds, 3), "peak_mib": peak,
              "phase_seconds": {name: round((events[end] - events[start]) / 1e9, 3)
                                for name, start, end in periods}}
    (work / "phase-report.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(result, flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True)
    parser.add_argument("--pairs", type=int, default=3)
    parser.add_argument("--phase-only", action="store_true")
    parser.add_argument("--host", type=Path)
    parser.add_argument("--seed", type=Path)
    parser.add_argument("--native", type=Path)
    parser.add_argument("--entry", type=Path)
    parser.add_argument("--expected", default="d1ccd905f5c5c39ccf283ddecaf8b7c6efa7f10daf90f7e5318bb8c4be63e1da")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[2]
    sdk = root / "huaBin"
    host = (args.host or sdk / "bin/hua.exe").resolve()
    seed = (args.seed or sdk / "lib/bootstrap/compiler.huab").resolve()
    native = (args.native or sdk / "lib/compiler/hua-archive.exe").resolve()
    entry = (args.entry or root / "selfhost/archive_main.hua").resolve()
    work = args.work.resolve()
    work.mkdir(parents=True)
    env = os.environ.copy()
    for name in ("HUA_NO_REGISTER_VM", "HUA_NO_NATIVE_LOOPS", "HUA_NO_METHOD_JIT", "HUA_PATH"):
        env.pop(name, None)

    if args.phase_only:
        phase_probe(root, work, host, entry, env, args.expected.lower())
        return

    modes = ("default", "method-off", "native")
    report = {"inputs": {str(x): digest(x) for x in (host, seed, native, entry)}, "runs": []}
    print(f"Results directory {work}", flush=True)
    for index in range(args.pairs):
        order = modes if index % 2 == 0 else modes[::-1]
        for mode in order:
            label = f"{index + 1}-{mode}"
            artifact = work / f"{label}.huab"
            options = env.copy()
            if mode == "method-off":
                options["HUA_NO_METHOD_JIT"] = "1"
            if mode == "native":
                command = [native, entry, artifact]
            else:
                command = [host, "run", seed, "--execution-profile", "compiler", "--report-budget",
                           "--", entry, artifact]
            seconds, peak = run(work, label, command, options)
            receipt = json.loads((work / f"{label}.stdout").read_bytes())
            metrics = None
            if mode != "native":
                metrics = json.loads((work / f"{label}.stderr").read_bytes())
            if receipt["status"] != "ok" or not artifact.is_file():
                raise SystemExit(f"{label} failed to publish. Logs were saved in {work}.")
            sha = digest(artifact)
            result = {"mode": mode, "wall_seconds": round(seconds, 3), "peak_mib": peak,
                      "sha256": sha, "receipt": receipt, "budget": metrics}
            report["runs"].append(result)
            (work / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
            print(label, result["wall_seconds"], peak, sha, metrics, flush=True)
            if sha != args.expected.lower():
                raise SystemExit(f"{label} differs from the reference HUAB.")
    report["median_seconds"] = {
        mode: statistics.median(run["wall_seconds"] for run in report["runs"] if run["mode"] == mode)
        for mode in modes
    }
    (work / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(report["median_seconds"])


if __name__ == "__main__":
    main()
