"""D024-A/D034: compare the release language across six SDK execution paths."""
import argparse
from collections import Counter
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
DATA = ROOT / "tests/data"
ROUTES = ("ast", "vm", "host", "seed", "archive", "exe")
REJECT = ("static", "parse")


def load(path):
    return json.loads(path.read_text(encoding="utf-8"))


def source_of(case):
    if "fixture" in case:
        path = ROOT / case["fixture"]
        out = path.with_suffix(".stdout")
        return path.read_text(encoding="utf-8"), out.read_text(encoding="utf-8") if out.exists() else case.get("output", "")
    return case["source"], case.get("output", "")


def guard(source):
    lines = source.splitlines(keepends=True)
    i = 0
    while i < len(lines) and (not lines[i].strip() or lines[i].lstrip().startswith("import ")):
        i += 1
    lines.insert(i, 'print("UNEXPECTED_EXECUTION")\nunwrap(coverage_fs.write_text("forbidden.txt","effect"))\n')
    return "import std.fs as coverage_fs\n" + "".join(lines)


def diagnostic(text):
    # Accept both CLI diagnostics and the archive compiler's structured receipt.
    code = re.search(r"error\[(E\d{4})\]|(E\d{4})@\d+:\d+", text)
    site = re.search(r"-->\s+(.+?):(\d+):(\d+)(?:\s|$)", text)
    receipt = re.search(r"E\d{4}@(\d+):(\d+)(?: \[([^\]]+)\])?", text)
    location = ""
    if site:
        location = f"{Path(site[1]).name}:{site[2]}:{site[3]}"
    elif receipt:
        location = f"{receipt[3] or 'main.hua'}:{receipt[1]}:{receipt[2]}"
    return (code[1] or code[2] if code else ""), location


def invoke(cmd, cwd, env, stdin="", limit=20):
    return subprocess.run(cmd, cwd=cwd, env=env, input=stdin, capture_output=True,
                          encoding="utf-8", errors="replace", timeout=limit)


def build(route, sdk, src, target, work, env):
    host = sdk / "bin/hua.exe"
    if route in ("seed", "archive"):
        prefix = ([host, "run", sdk / "lib/bootstrap/compiler.huab", "--execution-profile", "compiler", "--"]
                  if route == "seed" else [sdk / "lib/compiler/hua-archive.exe"])
        proc = invoke([*prefix, src, target], work, env, limit=60)
        if proc.returncode:
            return "tool", proc.returncode, proc.stderr + proc.stdout
        data = json.loads(proc.stdout)
        if data.get("schema") != "hua.archive.result.v1" or data.get("status") not in ("ok", "error"):
            raise ValueError(f"bad {route} receipt: {data}")
        if data["status"] == "error":
            return "reject", 0, data["error"]
    else:
        flags = ["--release"] if route == "exe" else []
        # Keep the C++ oracle independent of the SDK's default Hua driver.
        build_env = dict(env, HUA_BUILD_BACKEND="host") if route == "host" else env
        if route == "build":
            build_env = env.copy()
            build_env.pop("HUA_BUILD_BACKEND", None)
        proc = invoke([host, "build", *flags, src, "-o", target], work, build_env, limit=120)
        if proc.returncode:
            return "reject", proc.returncode, proc.stderr + proc.stdout
    return "ok", 0, ""


def verify_case(case, sdk, folder, routes=ROUTES):
    source, expected = source_of(case)
    reject = case["phase"] in REJECT
    src_dir = folder / "sources"
    src_dir.mkdir(parents=True)
    src = src_dir / "main.hua"
    src.write_text(guard(source) if reject else source, encoding="utf-8")
    for name, text in case.get("modules", {}).items():
        module = src_dir / name
        module.parent.mkdir(parents=True, exist_ok=True)
        module.write_text(text, encoding="utf-8")
    host = sdk / "bin/hua.exe"
    env = dict(os.environ, HUA_HOME=str(sdk), HUA_RELEASE_CACHE=str(folder / "cache"))
    results = {}
    pending = {}

    def record(route, phase, status, output, errors):
        work = folder / route
        code, location = diagnostic(errors)
        issues = []
        expected_phase = "reject" if reject else "run"
        if phase != expected_phase:
            issues.append("phase")
        if code != case.get("error", ""):
            issues.append("code")
        # Archive compilers return a JSON rejection with process status 0.
        want_status = 0 if reject and route in ("seed", "archive") else int("error" in case)
        if status != want_status:
            issues.append("exit")
        if output != (expected if phase == "run" else ""):
            issues.append("stdout")
        if "error" in case and location != case["location"]:
            issues.append("location")
        if "UNEXPECTED_EXECUTION" in output or (work / "forbidden.txt").exists():
            issues.append("side-effect")
        if phase != "run" and any((work / file).exists() for file in ("out.huab", "out.exe")):
            issues.append("artifact")
        if reject and phase == "run":
            issues.append("accepted")
        for filename, content in case.get("files", {}).items():
            file = work / filename
            if not file.is_file() or file.read_bytes() != content.encode("utf-8"):
                issues.append("file")
        row = dict(phase=phase, exit=status, stdout=output, code=code, location=location, issues=issues)
        if errors:
            row["diagnostic"] = errors[:1200]
        results[route] = row

    for route in routes:
        work = folder / route
        work.mkdir()
        args = ["--", *case["arguments"]] if case.get("arguments") else []
        if route in ("ast", "vm"):
            proc = invoke([host, "interpret" if route == "ast" else "run", src, *args],
                          work, env, case.get("input", ""))
            record(route, "reject" if reject and proc.returncode else "run",
                   proc.returncode, proc.stdout, proc.stderr)
            continue
        target = work / ("out.exe" if route == "exe" else "out.huab")
        state, status, errors = build(route, sdk, src, target, work, env)
        if state != "ok" or reject or not target.is_file():
            record(route, state if state != "ok" else "unexpected-build", status, "", errors)
        else:
            pending[route] = target
    # Hide the whole import closure before executing any generated artifact.
    src_dir.rename(folder / "hidden")
    isolated = dict(env, HUA_HOME=str(folder / "no-sdk"))
    for route, target in pending.items():
        cmd = [target] if route == "exe" else [host, "run", target]
        if case.get("arguments"):
            if route != "exe":
                cmd.append("--")
            cmd.extend(case["arguments"])
        proc = invoke(cmd, target.parent, isolated, case.get("input", ""))
        record(route, "run", proc.returncode, proc.stdout, proc.stderr)
    return results


def signature(row):
    return [row[k] for k in ("phase", "exit", "code", "location", "issues")]


def classify(row, known):
    if not row["issues"]:
        return "resolved" if known else "pass"
    # Never waive a successful wrong execution or unintended side effect.
    if known and row["phase"] == "reject" and row["code"] and not row["stdout"] and \
            set(row["issues"]) <= {"phase", "code", "location", "exit"} and signature(row) == known:
        return "known"
    return "fail"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk", type=Path, default=ROOT / "huaBin")
    parser.add_argument("--report", type=Path, default=ROOT / "tests/build/language-coverage.json")
    parser.add_argument("--strict", action="store_true", help="Fail also on tracked gaps")
    parser.add_argument("--build-parity", action="store_true",
                        help="Compare the public default build against the C++ host on the same fixtures")
    parser.add_argument("ids", nargs="*")
    args = parser.parse_args()
    sdk = args.sdk.resolve()
    baseline = load(DATA / "language_baseline.json")
    coverage = load(DATA / "language_coverage.json")
    cases = baseline["features"] + coverage["extra"]
    by_id = {c["id"]: c for c in cases}
    if len(by_id) != len(cases) or set(args.ids) - by_id.keys():
        parser.error("duplicate case or unknown selector")
    cases = [by_id[i] for i in args.ids] if args.ids else cases
    if set(coverage["known"]) - by_id.keys():
        parser.error("stale case in known gaps")
    known = {}
    for key, gap in coverage["known"].items():
        known[key] = {}
        for route in gap["routes"]:
            status = 0 if route in ("seed", "archive") else 1
            issues = ["code"] if by_id[key]["phase"] in REJECT else ["phase", "code"]
            if status and "phase" in issues:
                issues.append("exit")
            known[key][route] = ["reject", status, gap["code"], gap["location"], issues]
    if any(set(group) - set(ROUTES) for group in known.values()):
        parser.error("stale case or route in known gaps")
    routes = ("host", "build") if args.build_parity else ROUTES
    report = dict(schema="hua.language.coverage.v1", baseline=baseline["version"],
                  sdk_sha256=hashlib.sha256((sdk / "manifest.json").read_bytes()).hexdigest(),
                  routes=routes, complete=False, rows=[])
    args.report.parent.mkdir(parents=True, exist_ok=True)

    def save():
        args.report.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    totals = Counter()
    save()
    with tempfile.TemporaryDirectory(prefix="hua-coverage-") as tmp:
        for case in cases:
            key = case["id"]
            if "error" in case:
                case["location"] = coverage["locations"][key]
            case["files"] = coverage["files"].get(key, {})
            try:
                result = verify_case(case, sdk, Path(tmp) / key, routes)
            except (subprocess.TimeoutExpired, OSError, ValueError) as exc:
                report.update(stopped_at=key, reason=str(exc))
                save()
                raise
            for route, row in result.items():
                row["status"] = classify(row, known.get(key, {}).get(route))
                totals[row["status"]] += 1
            report["rows"].append(dict(id=key, title=case["title"], phase=case["phase"], results=result))
            report["totals"] = dict(totals)
            save()
            gaps = [f"{route}={row['status']}:{row['code']}" for route, row in result.items()
                    if row["status"] != "pass"]
            print(key, " ".join(gaps) or "pass", flush=True)
    report["complete"] = True
    save()
    print(dict(totals), args.report)
    return int(bool(totals["fail"] or totals["resolved"] or (args.strict and totals["known"])))


if __name__ == "__main__":
    raise SystemExit(main())
