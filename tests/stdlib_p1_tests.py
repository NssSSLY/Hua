"""D044/D006: real SDK imports, host engines, source-free bytecode and Hua compilers."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

FIXTURES = Path(__file__).resolve().parent / "fixtures" / "stdlib_p1"
EXPECTED = {
    "lazy": "[]\nread 0\nread 1\nread 2\n[0, 6]\nread 0\nread 1\nread 2\nread 3\nread 4\nread 5\n"
            "[[0, 1, 2], [3, 4]]\nread 0\n0\ntrue true\n",
    "stop": "read 0\nread 1\nmap failed\nread 0\nread 1\nread 2\nread 3\nsource failed\n"
            "read 0\nread 1\nread 2\nfold failed\ntrue\n17\n",
    "keys": "2 2 5\na b 2\ngroup: duplicate key\nkey a\nkey b\nbad key\n0 0\n",
    "errcase": "twice 4\nnext 8\n9\n[config] read\ntrue false\nrecover load\n7\n",
    "real": "[alpha, beta]\ntail\n",
    "cursor": "iter: source did not advance\niter: negative cursor\n",
    "twotypes": "1 1\n",
    "pressure": "[0, 5000, 10000]\n",
    "pipeline": "[3, 4, 5]\n[[3, 4, 5], [6]]\n[0, 3, 6, 9, 12]\n",
    "groups": "3\n[1, 3, 5] [2, 2]\n[1, 2]\ngroup: duplicate key\n2\n",
    "privatecase": None,
}


def verify(args, work):
    host = args.host.resolve()
    env = dict(os.environ, HUA_HOME=str(args.sdk.resolve()))
    sources = work / "source"
    shutil.copytree(FIXTURES, sources)
    (work / "events.txt").write_bytes(b"alpha\n\nbeta\ntail\n")

    def invoke(*cmd, code=0, standalone=False):
        settings = dict(env, HUA_HOME=str(work / "no-sdk")) if standalone else env
        result = subprocess.run(cmd, cwd=work, env=settings, timeout=30,
                                capture_output=True, encoding="utf-8")
        assert result.returncode == code, (cmd, result.stdout, result.stderr)
        return result.stdout, result.stderr

    cases = []
    for name, expected in EXPECTED.items():
        src = sources / (name + ".hua")
        options = ["--execution-profile", "compiler"] if name == "pressure" else []
        for route in ("interpret", "run"):
            output, error = invoke(host, route, src, *options, code=int(expected is None))
            if expected is None:
                assert "E5003" in error, (name, route, error)
            else:
                assert output == expected, (name, route, output, expected)
        artifact = work / (name + ".huab")
        _, error = invoke(host, "build", src, "-o", artifact, code=int(expected is None))
        if expected is None:
            assert "E5003" in error and not artifact.exists(), error
        else:
            cases.append((artifact, options, expected))
        for i, path in enumerate(args.compiler):
            compiler = path.resolve()
            dest = work / f"{name}-{i}.huab"
            prefix = [host, "run", compiler, "--execution-profile", "compiler", "--"] \
                if compiler.suffix == ".huab" else [compiler]
            data = json.loads(invoke(*prefix, src, dest)[0])
            if expected is None:
                assert "E5003" in data.get("error", "") and not dest.exists(), data
            else:
                assert data["status"] == "ok", (name, data)
                cases.append((dest, options, expected))

    sources.rename(work / "hidden")
    for artifact, options, expected in cases:
        output, _ = invoke(host, "run", artifact, *options, standalone=True)
        assert output == expected, (artifact, output, expected)
    print(f"{len(EXPECTED)} cases, {len(cases)} source-free artifacts, {len(args.compiler)} Hua compilers")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("host", type=Path)
    parser.add_argument("sdk", type=Path)
    parser.add_argument("--compiler", type=Path, action="append", default=[])
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="hua-stdlib-p1-") as directory:
        verify(args, Path(directory))
