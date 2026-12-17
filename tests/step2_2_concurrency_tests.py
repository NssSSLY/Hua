"""End-to-end verification for Step 2.2 (2.2a fail-fast & taskgroup reclamation, 2.2b std.conc, 2.2c-1 TryFastSync)."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

REPO = Path(__file__).resolve().parents[1]
HUA = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else (REPO / "tests/build/hua.exe")
HUA_HOME = Path(os.environ["HUA_HOME"]).resolve() if "HUA_HOME" in os.environ else (REPO / "huaBin")

FAST_SIGNAL_BENCH = """
import std.signal as sig
import std.test as test
import std.time as time

fn main() {
    let sub = unwrap(sig.subscribe(["SIGINT"]))
    defer sig.close(sub)
    let t0 = time.monotonic_ns()
    for i in 0..10000 {
        unwrap(sig.raise("SIGINT"))
        test.equal(unwrap(unwrap(sig.wait(sub, 1000))), "SIGINT")
    }
    let elapsed_us = time.since_ns(t0) // 1000
    print("TRYFAST_SIGNAL_OK", "ops=10000", "elapsed_us=", elapsed_us)
}
"""


def run_cmd(cmd, cwd, env, timeout=45):
    t0 = time.monotonic()
    res = subprocess.run(cmd, cwd=cwd, env=env, capture_output=True, encoding="utf-8", timeout=timeout)
    ms = int((time.monotonic() - t0) * 1000)
    return res, ms


def main():
    env = dict(os.environ, HUA_HOME=str(HUA_HOME))
    fixtures = REPO / "tests/fixtures"
    with tempfile.TemporaryDirectory(prefix="hua-step2-2-") as tmp:
        work = Path(tmp)

        # 1. Case A & Case B across interpret, run, and source-free host HUAB 38
        for name, expected in [
            ("step2_2_case_a_batch.hua", "CASE_A_OK"),
            ("step2_2_case_b_backpressure.hua", "CASE_B_OK"),
        ]:
            src = fixtures / name
            for mode in ("interpret", "run"):
                res, ms = run_cmd([HUA, mode, src], work, env)
                assert res.returncode == 0 and expected in res.stdout, (name, mode, res.returncode, res.stdout, res.stderr)
                print(f"PASS {name} [{mode}] ({ms} ms): {res.stdout.strip()}")
            huab = work / (src.stem + ".huab")
            res, _ = run_cmd([HUA, "build", src, "-o", huab], work, env)
            assert res.returncode == 0, (name, "build", res.stderr)
            res, ms = run_cmd([HUA, "run", huab], work, env)
            assert res.returncode == 0 and expected in res.stdout, (name, "huab", res.returncode, res.stdout, res.stderr)
            print(f"PASS {name} [huab] ({ms} ms): {res.stdout.strip()}")

        # 2. Case C (fail-fast + defer cleanup + E4004) across interpret, run, and HUAB
        src_c = fixtures / "step2_2_case_c_failfast.hua"
        huab_c = work / "step2_2_case_c_failfast.huab"
        res, _ = run_cmd([HUA, "build", src_c, "-o", huab_c], work, env)
        assert res.returncode == 0, ("case_c build", res.stderr)
        for label, target in [("interpret", src_c), ("run", src_c), ("huab", huab_c)]:
            cmd = [HUA, "interpret" if label == "interpret" else "run", target]
            res, ms = run_cmd(cmd, work, env)
            assert res.returncode != 0, (label, "expected non-zero exit")
            assert "CLEANUP_EXECUTED" in res.stdout, (label, res.stdout, res.stderr)
            assert "E4004" in res.stderr, (label, res.stdout, res.stderr)
            assert ms < 1000, (label, f"fail-fast too slow: {ms} ms (sibling wait is 2000 ms)")
            print(f"PASS step2_2_case_c_failfast.hua [{label}] ({ms} ms, E4004 + CLEANUP_EXECUTED)")

        # 3. 2.2c-1 TryFastSync ready-path signal wait (10,000 ops)
        fast_src = work / "tryfast_signal.hua"
        fast_src.write_text(FAST_SIGNAL_BENCH, encoding="utf-8")
        res, ms = run_cmd([HUA, "run", fast_src], work, env)
        assert res.returncode == 0 and "TRYFAST_SIGNAL_OK" in res.stdout, (res.returncode, res.stdout, res.stderr)
        print(f"PASS TryFastSync signal wait [run] ({ms} ms): {res.stdout.strip()}")

    print("ALL STEP 2.2 CHECKS PASSED")


if __name__ == "__main__":
    main()
