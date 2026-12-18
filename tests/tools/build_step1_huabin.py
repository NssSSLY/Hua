#!/usr/bin/env python3
"""Rebuild G1 -> G2 (G1==G2), A2, verify C2==C3, and stage a Windows SDK without touching huaBin."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TOOLCHAIN = ROOT / ".tools/llvm-mingw-20260922-ucrt-x86_64"


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def clean_env(extra: dict[str, str] | None = None) -> dict[str, str]:
    env = os.environ.copy()
    sys_root = os.environ.get("SystemRoot", r"C:\Windows")
    env["PATH"] = str(Path(sys_root) / "System32")
    for name in list(env):
        if name.startswith("HUA_"):
            del env[name]
    if extra:
        env.update(extra)
    return env


def run_step(label: str, argv: list[str | Path], cwd: Path, env: dict[str, str], timeout: int = 610) -> tuple[float, subprocess.CompletedProcess[str]]:
    print(f"[START] {label}", flush=True)
    t0 = time.perf_counter()
    proc = subprocess.run(
        [str(a) for a in argv],
        cwd=str(cwd),
        env=env,
        capture_output=True,
        text=True,
        encoding="utf-8",
        timeout=timeout,
    )
    dt = round(time.perf_counter() - t0, 3)
    print(f"[DONE]  {label} ({dt}s, rc={proc.returncode})", flush=True)
    if proc.returncode != 0:
        sys.stderr.write(f"=== STDOUT ({label}) ===\n{proc.stdout}\n=== STDERR ({label}) ===\n{proc.stderr}\n")
        raise RuntimeError(f"{label} failed with exit code {proc.returncode}")
    return dt, proc


def build_compiler(sdk, generator, entry, output, job, jobs):
    """Compile independent units in a fresh directory. No shared object or executable cache."""
    job.mkdir()
    started = time.monotonic()
    release = json.loads((sdk / "manifest.json").read_text(encoding="utf-8"))["native_release"]
    clang = sdk / release["clang"]
    env = clean_env({"HUA_HOME": str(sdk)})
    env["PATH"] = str(clang.parent) + os.pathsep + env["PATH"]
    tool = [clang, "--no-default-config", "--config=" + str(clang.with_name("x86_64-w64-windows-gnu.cfg"))]

    def invoke(name, argv):
        remaining = 600 - (time.monotonic() - started)
        if remaining <= 0:
            raise TimeoutError(job)
        with (job / (name + ".log")).open("wb") as log:
            result = subprocess.run(argv, cwd=job, env=env, stdout=subprocess.PIPE,
                                    stderr=log, timeout=remaining)
        if result.returncode:
            raise RuntimeError(f"{job.name}: see {job / (name + '.log')}")
        return result.stdout

    print(f"[START] {job.name} from {generator.name}", flush=True)
    raw = invoke("emit", [generator, "emit-release", sdk / "src/compiler" / entry, job])
    (job / "receipt.json").write_bytes(raw)
    receipt = json.loads(raw)
    if receipt["schema"] != "hua.native.modules.v1" or receipt["status"] != "ok":
        raise RuntimeError(receipt)
    ids = [unit["id"] for unit in receipt["units"]]
    if (not 2 <= len(ids) <= 513 or len(set(ids)) != len(ids) or ids[-1] != "entry"
            or not all(re.fullmatch(r"u[0-9_]{1,15}", name) for name in ids[:-1])):
        raise ValueError(ids)

    def compile_unit(name):
        invoke(name, [*tool, "-std=c++20", "-O2", "-DNDEBUG", "-DHUA_NATIVE_COUNT_STEPS=0",
                      "-isysroot", sdk, "-Xclang", "-fvalidate-ast-input-files-content",
                      "-include-pch", sdk / "include/hua/release_runtime.pch",
                      f"-ffile-prefix-map={job}=.", f"-ffile-prefix-map={sdk}=./sdk",
                      "-I", sdk / release["headers"], "-c", name + ".cpp", "-o", name + ".obj"])

    with ThreadPoolExecutor(max_workers=jobs) as pool:
        # Schedule large units first, but always link in the generator's order.
        order = sorted(ids, key=lambda name: -(job / (name + ".cpp")).stat().st_size)
        list(pool.map(compile_unit, order))
    invoke("link", [*tool, "--ld-path=" + str(sdk / release["linker"]), "-static",
                    "-Wl,--stack,67108864", "-Wl,--no-insert-timestamp", "-s", "-Wl,--gc-sections",
                    "-Wl,--icf=safe", "-Wl,--build-id=none", *(name + ".obj" for name in ids),
                    sdk / release["semantics"], sdk / release["frontend"],
                    "-lpthread", "-lbcrypt", "-lws2_32", "-o", "compiler.exe"])
    os.replace(job / "compiler.exe", output)
    elapsed = round(time.monotonic() - started, 3)
    print(f"[DONE] {job.name}: {len(ids)} units in {elapsed}s", flush=True)
    return elapsed


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work-dir", type=Path, required=True, help="New directory under tests/artifacts")
    parser.add_argument("--jobs", type=int, choices=range(1, 9), default=4)
    args = parser.parse_args()
    work = args.work_dir.resolve()
    if not work.is_relative_to((ROOT / "tests/artifacts").resolve()) or work.exists():
        parser.error("Use a new directory under tests/artifacts")
    if not __debug__:
        parser.error("Verification requires Python assertions")
    build_dir = ROOT / "tests/build"
    current_sdk = ROOT / "huaBin"
    kit_input = work / "kit-input"
    stage1 = work / "stage1-sdk"
    sys.path.insert(0, str(ROOT / "tests"))
    from windows_release_sdk_tests import verify_inventory

    summary: dict[str, object] = {"steps": {}}

    cache = (build_dir / "CMakeCache.txt").read_text(encoding="utf-8")
    cmake = next(line.split("=", 1)[1] for line in cache.splitlines() if line.startswith("CMAKE_COMMAND:INTERNAL="))
    if "CMAKE_BUILD_TYPE:STRING=Release" not in cache:
        parser.error("Configure tests/build for Release first")
    run_step("contract", [sys.executable, ROOT / "tests/tools/sync_stdlib_contract.py", "--check", "--skip-sdk"], ROOT, clean_env())
    run_step("reference", [sys.executable, ROOT / "tools/reference/build.py", "--check"], ROOT, clean_env())
    run_step("host", [cmake, "--build", build_dir, "--target", "hua", "hua_semantics", "hua_frontend",
                      "-j", str(args.jobs)], ROOT, os.environ.copy())
    work.mkdir(parents=True)
    kit_input.mkdir()

    for name in ("hua.exe", "libhua_semantics.a", "libhua_frontend.a", "wasmtime.dll", "wasmtime-LICENSE.txt"):
        shutil.copy2(build_dir / name, kit_input / name)
    shutil.copy2(current_sdk / "lib/compiler/hua-generator.exe", kit_input / "generator.exe")
    shutil.copy2(current_sdk / "lib/compiler/hua-archive.exe", kit_input / "archive.exe")
    shutil.copy2(current_sdk / "lib/compiler/hua-check.exe", kit_input / "check.exe")

    # 1. Assemble stage1-sdk with new host, new static libs, new release_main.hua, and seed G0
    dt, _ = run_step(
        "stage1-sdk-assemble",
        [
            sys.executable,
            ROOT / "scripts/package-windows-sdk.py",
            "--build-dir",
            kit_input,
            "--toolchain",
            TOOLCHAIN,
            "--destination",
            stage1,
        ],
        ROOT,
        clean_env(),
    )
    summary["steps"]["stage1_assemble_s"] = dt

    rel_env = clean_env({"HUA_HOME": str(stage1)})
    stage_hua = stage1 / "bin/hua.exe"
    stage_digest = sha256(stage1 / "manifest.json")
    stage_files = verify_inventory(stage1)
    g0 = stage1 / "lib/compiler/hua-generator.exe"
    g1_exe = work / "g1-generator.exe"
    g2_exe = kit_input / "generator.exe"
    summary["g0_sha256"] = sha256(g0)
    summary["steps"]["build_g1_s"] = build_compiler(stage1, g0, "native_main.hua", g1_exe, work / "G1", args.jobs)
    summary["g1_sha256"] = sha256(g1_exe)
    summary["steps"]["build_g2_s"] = build_compiler(stage1, g1_exe, "native_main.hua", g2_exe, work / "G2", args.jobs)
    summary["g2_sha256"] = sha256(g2_exe)

    # Verify G1 vs G2 emitted C++ fixed point on selfhost/native_main.hua
    g1_cpp = work / "g1-self.cpp"
    g2_cpp = work / "g2-self.cpp"
    dt1, _ = run_step("emit-cpp-G1", [g1_exe, "emit", ROOT / "selfhost/native_main.hua", g1_cpp], ROOT, rel_env)
    dt2, _ = run_step("emit-cpp-G2", [g2_exe, "emit", ROOT / "selfhost/native_main.hua", g2_cpp], ROOT, rel_env)
    assert g1_cpp.stat().st_size and sha256(g1_cpp) == sha256(g2_cpp), "G1 and G2 emitted different C++!"
    summary["cpp_fixed_point_sha256"] = sha256(g1_cpp)
    summary["steps"]["emit_cpp_g1_s"] = dt1
    summary["steps"]["emit_cpp_g2_s"] = dt2

    a2_exe = kit_input / "archive.exe"
    checker = kit_input / "check.exe"
    summary["steps"]["build_a2_s"] = build_compiler(stage1, g2_exe, "archive_main.hua", a2_exe, work / "A2", args.jobs)
    summary["a2_sha256"] = sha256(a2_exe)
    summary["steps"]["build_checker_s"] = build_compiler(stage1, g2_exe, "check_main.hua", checker, work / "checker", args.jobs)
    summary["checker_sha256"] = sha256(checker)
    assert sha256(stage1 / "manifest.json") == stage_digest
    verify_inventory(stage1)

    # 5. Verify C2 == C3 HUAB fixed point on the current archive compiler.
    c2_huab = work / "compiler-c2.huab"
    c3_huab = work / "compiler-c3.huab"
    dt_c2, proc_c2 = run_step("build-C2-native", [a2_exe, ROOT / "selfhost/archive_main.hua", c2_huab], ROOT, rel_env)
    c2_receipt = json.loads(proc_c2.stdout)
    assert c2_receipt["status"] == "ok", c2_receipt
    run_step("check-C2", [stage_hua, "check", c2_huab], ROOT, rel_env)

    dt_c3, proc_c3 = run_step(
        "build-C3-vm",
        [
            stage_hua,
            "run",
            c2_huab,
            "--execution-profile",
            "compiler",
            "--report-budget",
            "--",
            ROOT / "selfhost/archive_main.hua",
            c3_huab,
        ],
        ROOT,
        rel_env,
    )
    c3_receipt = json.loads(proc_c3.stdout)
    assert c3_receipt["status"] == "ok", c3_receipt
    run_step("check-C3", [stage_hua, "check", c3_huab], ROOT, rel_env)
    assert sha256(c2_huab) == sha256(c3_huab), "C2 and C3 HUAB differ!"
    summary["c2_c3_sha256"] = sha256(c2_huab)
    summary["c2_c3_bytes"] = c2_huab.stat().st_size
    summary["c2_receipt"] = c2_receipt
    summary["c3_budget_stderr"] = proc_c3.stderr.strip()
    summary["steps"]["build_c2_native_s"] = dt_c2
    summary["steps"]["build_c3_vm_s"] = dt_c3
    # Never overwrite the installed SDK or remove a previous run.
    staged_final = work / "staged-final-huaBin"
    dt_final, _ = run_step(
        "final-huaBin-assemble",
        [
            sys.executable,
            ROOT / "scripts/package-windows-sdk.py",
            "--build-dir",
            kit_input,
            "--toolchain",
            TOOLCHAIN,
            "--destination",
            staged_final,
        ],
        ROOT,
        clean_env(),
    )
    summary["steps"]["final_huabin_assemble_s"] = dt_final

    files = verify_inventory(staged_final)
    assert files.keys() == stage_files.keys()
    for rel, meta in files.items():
        if rel == "lib/windows-x86_64/hua_native_scalar.obj":
            # LLVM-MinGW stamps the x64 COFF header with the compilation time.
            first, last = (directory.joinpath(rel).read_bytes() for directory in (stage1, staged_final))
            assert first[:2] == last[:2] == b"\x64\x86"
            assert first[:4] == last[:4] and first[8:] == last[8:], rel
        elif meta["role"] not in {"native_compiler", "precompiled_header"}:
            assert meta["sha256"] == stage_files[rel]["sha256"], f"Input changed: {rel}"
    for name, key in (("generator", "g2"), ("archive", "a2"), ("check", "checker")):
        assert files[f"lib/compiler/hua-{name}.exe"]["sha256"] == summary[f"{key}_sha256"]
    summary["files"] = len(files)
    for sdk in (stage1, staged_final):
        run_step("sources", [sys.executable, ROOT / "tests/tools/sync_stdlib_contract.py", "--check", "--sdk", sdk], ROOT, clean_env())
    summary["manifest_sha256"] = sha256(staged_final / "manifest.json")
    (work / "summary.json").write_text(json.dumps(summary, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(summary, ensure_ascii=False, indent=2), flush=True)


if __name__ == "__main__":
    main()
