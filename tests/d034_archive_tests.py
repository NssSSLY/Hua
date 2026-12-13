"""D034: reject unsupported and damaged HUAB before user code can run."""
import argparse
import base64
import hashlib
import os
from pathlib import Path
import tempfile

from language_coverage import DATA, ROOT, build, diagnostic, guard, invoke, load


def damaged(blob):
    if len(blob) <= 32 or not blob.startswith(b"HUAB"):
        raise ValueError("expected a complete HUAB file")
    yield "truncated", blob[:-1]
    yield "crc", blob[:-1] + bytes([blob[-1] ^ 1])
    for name, offset, value in (("format", 8, 0xffffffff), ("abi", 12, 0xffffffff), ("flags", 28, 1)):
        yield name, blob[:offset] + value.to_bytes(4, "little") + blob[offset + 4:]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk", type=Path, default=ROOT / "huaBin")
    sdk = parser.parse_args().sdk.resolve()
    host = sdk / "bin/hua.exe"
    env = dict(os.environ, HUA_HOME=str(sdk))
    with tempfile.TemporaryDirectory(prefix="hua-d034-") as tmp:
        work = Path(tmp)
        isolated = dict(env, HUA_HOME=str(work / "no-sdk"))
        marker = work / "forbidden.txt"
        src = work / "main.hua"
        src.write_text(guard(""), encoding="utf-8")
        archives = {}
        for route in ("host", "seed", "archive"):
            target = work / f"{route}.huab"
            state, _, msg = build(route, sdk, src, target, work, env)
            if state != "ok" or marker.exists():
                raise AssertionError((route, state, msg))
            archives[route] = target
        src.unlink()
        invalid = {}
        for route, target in archives.items():
            # The unmodified program must actually produce both effects.
            result = invoke([host, "run", target], work, isolated)
            if result.returncode or result.stdout != "UNEXPECTED_EXECUTION\n" or marker.read_bytes() != b"effect":
                raise AssertionError((route, result.stdout, result.stderr))
            marker.unlink()
            for kind, data in damaged(target.read_bytes()):
                invalid[f"{route}-{kind}"] = data
        for case in load(DATA / "a01_unsupported_archives.json"):
            blob = base64.b64decode(case["base64"], validate=True)
            if hashlib.sha256(blob).hexdigest() != case["sha256"]:
                raise ValueError(case["id"])
            invalid[case["id"]] = blob
        for name, data in invalid.items():
            path = work / f"{name}.huab"
            path.write_bytes(data)
            for action in ("check", "bytecode", "run"):
                result = invoke([host, action, path], work, isolated)
                if (result.returncode != 1 or diagnostic(result.stderr)[0] != "E6002"
                        or result.stdout or marker.exists()):
                    raise AssertionError((name, action, result.returncode, result.stdout, result.stderr))
        print(f"{len(archives)} positive controls, {len(invalid)} archives x 3 rejections passed")


if __name__ == "__main__":
    main()
