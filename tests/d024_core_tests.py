"""Exercise the independent C05 report validator with real Hua output."""
import argparse
import copy
import json
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import hua_frontend


def load(path):
    return path.read_text(encoding="utf-8")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--sdk", type=Path, default=ROOT / "huaBin")
    args = parser.parse_args()
    host = args.sdk.resolve() / "bin/hua.exe"
    contract = json.loads(load(ROOT / "selfhost/contract.json"))
    contract["budgets"] = contract["compiler_budget"]["parser"]
    contract["analysis"]["budgets"] = contract["compiler_budget"]["analysis"]
    data = ROOT / "tests/data"
    cases = json.loads(load(data / "language_baseline.json"))["features"]
    cases += json.loads(load(data / "language_coverage.json"))["extra"]
    sources = {case["id"]: case.get("source") for case in cases}
    reports = {}
    with tempfile.TemporaryDirectory(prefix="hua-core-") as folder:
        work = Path(folder)
        image = work / "lowering.huab"
        subprocess.run([host, "build", ROOT / "selfhost/lowering_main.hua", "-o", image],
                       check=True, timeout=150)
        for key in ("F27", "F28", "C_TOP", "C_BATCH", "C_CLEAN", "C_DOC", "C_NARROW",
                    "C_GUARD", "C_CANCEL", "C_REL"):
            path = work / (key + ".hua")
            path.write_text(sources[key], encoding="utf-8")
            raw = subprocess.check_output([host, "run", image, "--execution-profile",
                                           "compiler", "--", path], timeout=45)
            report = json.loads(raw)
            hua_frontend.validate_lowering(report, contract)
            reports[key] = report

    for key, kind, field, old, replacement in [
        ("F27", "TypeName", "text", "int", "bool"),
        ("F27", "Name", "text", "$core$parallel_map", "$core$simd_check"),
        ("C_CLEAN", "Function", "type_name", "fn:main", "fn:unrelated"),
        ("C_TOP", "Function", "role", "local-function", "source"),
    ]:
        report = copy.deepcopy(reports[key])
        node = next(n for n in reversed(report["nodes"]) if n["kind"] == kind and n[field] == old)
        node[field] = replacement
        try:
            hua_frontend.validate_lowering(report, contract)
        except ValueError:
            continue
        raise AssertionError((key, kind, field, replacement))
    print("C05: 10 valid reports and 4 rejected changes")


if __name__ == "__main__":
    main()
