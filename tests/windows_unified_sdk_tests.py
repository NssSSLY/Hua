"""Windows release gate for the merged SDK, using a relocated copy and no installed Hua."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from language_coverage import verify_case
from stage1_io_json_tests import STAGE1_IO_PROGRAM, STAGE1_JSONX_PROGRAM
from windows_release_sdk_tests import verify as verify_release

ROOT = Path(__file__).resolve().parents[1]


def verify(sdk, report, readobj):
    report.mkdir(parents=True)
    manifest = sdk / "manifest.json"
    identity = hashlib.sha256(manifest.read_bytes()).hexdigest()
    for name in list(os.environ):
        if name.startswith("HUA_"):
            del os.environ[name]
    env = os.environ.copy()
    env["PATH"] = str(Path(os.environ["SystemRoot"]) / "System32")
    results = {}

    def run(name, script, *args, extra=None):
        print(name, flush=True)
        with (report / (name + ".log")).open("wb") as log:
            proc = subprocess.run([sys.executable, ROOT / "tests" / script, *args], cwd=ROOT,
                                  env=dict(env, **(extra or {})), stdout=log, stderr=subprocess.STDOUT)
        results[name] = proc.returncode
        if proc.returncode:
            print(f"FAILED: see {report / (name + '.log')}", flush=True)

    run("contract", "tools/sync_stdlib_contract.py", "--check", "--self-test", "--sdk", sdk)
    if results["contract"]:
        raise RuntimeError("Candidate does not match the source tree")
    with tempfile.TemporaryDirectory(prefix="Hua distribution ") as temp:
        work = Path(temp)
        if work.resolve().is_relative_to(ROOT):
            raise ValueError("TEMP must point outside this checkout")
        print("Relocating SDK and testing native release", flush=True)
        verify_release(sdk, work / "release", readobj, False)
        (report / "release.json").write_bytes((work / "release/report.json").read_bytes())
        copy = work / "release/Hua SDK 移动副本"
        assert hashlib.sha256((copy / "manifest.json").read_bytes()).hexdigest() == identity
        host = copy / "bin/hua.exe"
        run("cli", "cli_sdk_info_tests.py", copy)
        # Git reads the two historical hosts. The test isolates PATH again before starting Hua.
        run("legacy", "windows_huab39_tests.py", host, extra={"PATH": os.environ["PATH"]})
        run("io_json", "stage1_io_json_tests.py", host, "--sdk", copy)
        run("concurrency", "step2_2_concurrency_tests.py", host, extra={"HUA_HOME": str(copy)})
        run("network", "net_step2_3_tests.py", host, "--sdk", copy, extra={"HUA_BUILD_BACKEND": "host"})
        run("handoff", "task_return_tests.py", "--sdk", copy, "--bootstrap", "--release",
            "relay", "tcp_back", "deadline", extra={"HUA_BUILD_BACKEND": "host"})
        run("router", "language_coverage.py", "--sdk", copy, "--report", report / "router.json",
            "--strict", "D12_HTTP", "D12_PATHS", "D12_LAYERS", "D12_EXAMPLE")
        for name, case in (
            ("buffered", dict(source=STAGE1_IO_PROGRAM, output="STAGE1_IO_OK\n")),
            ("jsonx", dict(source=STAGE1_JSONX_PROGRAM, output="STAGE1_JSONX_OK\n")),
            ("http", dict(fixture="tests/fixtures/p2-http-concurrency.hua", output="HTTP server loopback passed\n")),
        ):
            print(name, flush=True)
            rows = verify_case(dict(phase="execute", **case), copy, work / name)
            (report / (name + ".json")).write_text(json.dumps(rows, indent=2), encoding="utf-8")
            results[name] = sum(bool(row["issues"]) for row in rows.values())
    assert hashlib.sha256(manifest.read_bytes()).hexdigest() == identity
    result = dict(manifest_sha256=identity, failures=results)
    (report / "summary.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(result, flush=True)
    return int(any(results.values()))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sdk", type=Path)
    parser.add_argument("report", type=Path)
    parser.add_argument("--readobj", type=Path,
                        default=ROOT / ".tools/llvm-mingw-20260922-ucrt-x86_64/bin/llvm-readobj.exe")
    args = parser.parse_args()
    if not __debug__:
        parser.error("Verification requires Python assertions")
    sys.exit(verify(args.sdk.resolve(), args.report.resolve(), args.readobj.resolve()))
