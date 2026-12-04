"""Hua config contract and optional pinned TOML 1.0 corpus."""
import argparse
from datetime import date, datetime, time
from hashlib import sha256
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
FIXTURES = Path(__file__).with_name("fixtures")
EXPECTED = "config 1.5 OK"
CORPUS_DIGEST = "87444659adf8576e668dd474c36754a8331b63a81094d1a2b47a6e5162c05cae"
CORPUS_ROOT = "toml-test-1.6.0/tests/"


def run(command, work, env, timeout=45):
    proc = subprocess.run(command, cwd=work, env=env, capture_output=True,
                          encoding="utf-8", timeout=timeout)
    if proc.returncode != 0:
        raise RuntimeError(f"{command}\nexit {proc.returncode}\n{proc.stdout[-5000:]}\n{proc.stderr}")
    return proc.stdout.strip()


def contract(hua, sdk, work, env):
    text = work / "config.hua"
    shutil.copyfile(FIXTURES / "config_step1_5.hua", text)
    args = ["--execution-profile", "compiler"]
    assert run([hua, "interpret", text, *args], work, env) == EXPECTED
    assert run([hua, "run", text, *args], work, env) == EXPECTED
    archives = [work / "host.huab"]
    run([hua, "build", text, "-o", archives[0]], work, env)
    if sdk:
        archives.append(work / "selfhost.huab")
        compiler = sdk / "lib/compiler/hua-archive.exe"
        receipt = json.loads(run([compiler, text, archives[-1]], work, env))
        assert receipt["status"] == "ok", receipt

    hidden = text.rename(text.with_suffix(".hidden"))
    without_sdk = {name: value for name, value in env.items() if name != "HUA_HOME"}
    for archive in archives:
        run([hua, "check", archive], work, without_sdk)
        assert run([hua, "run", archive, *args], work, without_sdk) == EXPECTED
    hidden.rename(text)

    if sdk:
        exe = work / "config.exe"
        run([hua, "build", "--release", text, "-o", exe], work, env, 120)
        text.rename(hidden)
        assert run([exe], work, without_sdk) == EXPECTED
    print(f"Config 1.5 passed {5 if sdk else 3} execution paths", flush=True)


def golden(value):
    if isinstance(value, list):
        return [golden(item) for item in value]
    if not isinstance(value.get("type"), str):
        return {key: golden(item) for key, item in value.items()}
    kind, text = value["type"], value["value"]
    if kind == "bool":
        return text == "true"
    return {
        "string": str, "integer": int, "float": float,
        "datetime": datetime.fromisoformat, "datetime-local": datetime.fromisoformat,
        "date-local": date.fromisoformat, "time-local": time.fromisoformat,
    }[kind](text)


def compare(actual, expected):
    if type(actual) is not type(expected):
        return False
    if isinstance(expected, dict):
        return actual.keys() == expected.keys() and all(
            compare(actual[key], val) for key, val in expected.items())
    if isinstance(expected, list):
        return len(actual) == len(expected) and all(map(compare, actual, expected))
    if isinstance(expected, float) and math.isnan(expected):
        return math.isnan(actual)
    return actual == expected


def official(hua, sdk, work, env, bundle):
    import tomllib

    assert sha256(bundle.read_bytes()).hexdigest() == CORPUS_DIGEST, "unexpected test bundle"
    inputs = work / "corpus"
    inputs.mkdir()
    with zipfile.ZipFile(bundle) as tests:
        cases = [name for name in tests.read(CORPUS_ROOT + "files-toml-1.0.0").decode().splitlines()
                 if name.endswith(".toml")]
        expected = {}
        for index, name in enumerate(cases):
            (inputs / f"{index}.toml").write_bytes(tests.read(CORPUS_ROOT + name))
            if name.startswith("valid/"):
                tagged = tests.read(CORPUS_ROOT + name[:-5] + ".json")
                expected[index] = golden(json.loads(tagged))
                (inputs / f"{index}.json").write_bytes(tagged)

    fixture = FIXTURES / "toml_corpus_driver.hua"
    args = [inputs, str(len(cases))]
    if sdk:
        exe = work / "corpus.exe"
        run([hua, "build", "--release", fixture, "-o", exe], work, env, 120)
        report = run([exe, *args], work, env, 120)
    else:
        report = run([hua, "run", fixture, "--execution-profile", "compiler", "--", *args],
                     work, env, 120)
    rows = report.splitlines()
    parsed = {int(row.split()[0]): row.split()[1] for row in rows}
    assert len(rows) == len(cases) and len(parsed) == len(cases), rows[-10:]
    failures = []
    accepted = rejected = 0
    for index, name in enumerate(cases):
        status = parsed[index]
        if index not in expected:
            if status == "ok":
                failures.append(f"accepted {name}")
            else:
                rejected += 1
        elif status != "ok":
            failures.append(f"rejected {name}: {status}")
        else:
            before = len(failures)
            for variant in ("encoded", "constructed"):
                data = (inputs / f"{index}.{variant}").read_text(encoding="utf-8")
                try:
                    actual = tomllib.loads(data)
                    if not compare(actual, expected[index]):
                        failures.append(f"wrong value {variant} for {name}: {data[:300]!r}")
                except tomllib.TOMLDecodeError as e:
                    failures.append(f"bad {variant} TOML for {name}: {e}: {data[:300]!r}")
            if len(failures) == before:
                accepted += 1
    print(f"TOML 1.0 v1.6.0: {accepted}/{len(expected)} valid (parsed and constructed encodes) "
          f"and {rejected}/{len(cases)-len(expected)} invalid", flush=True)
    if failures:
        raise AssertionError("\n".join(failures))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("hua", type=Path)
    parser.add_argument("--sdk", type=Path)
    parser.add_argument("--corpus", type=Path)
    parser.add_argument("--corpus-only", action="store_true")
    args = parser.parse_args()
    if args.corpus_only and args.corpus is None:
        parser.error("--corpus-only requires --corpus")
    hua = args.hua.resolve()
    with tempfile.TemporaryDirectory(prefix="hua-config-1p5-") as folder:
        work = Path(folder)
        sdk = args.sdk.resolve() if args.sdk else work / "sdk"
        if not args.sdk:
            (sdk / "src/std").mkdir(parents=True)
            for module in ("toml", "ini"):
                shutil.copyfile(ROOT / f"std/{module}.hua", sdk / f"src/std/{module}.hua")
            shutil.copyfile(ROOT / "scripts/linux-sdk-manifest.json", sdk / "manifest.json")
        env = dict(os.environ, HUA_HOME=str(sdk))
        if not args.corpus_only:
            contract(hua, args.sdk, work, env)
        if args.corpus:
            official(hua, args.sdk, work, env, args.corpus.resolve())


if __name__ == "__main__":
    main()
