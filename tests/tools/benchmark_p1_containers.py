"""Compare identical Map and Buffer work across the frozen host, candidate and C++ -O2."""
from argparse import ArgumentParser
import json
import os
from pathlib import Path
from statistics import median
import subprocess

HUA = {
    "map": """import std.maps as maps
fn measure(n int) int {
    var table = map[int]int{}
    for i in 0..n { table[i] = (i * 7 + 5) % 1000003 }
    var sum = 0
    for i in 0..n { sum += maps.get_or(table, i, 0) }
    return sum
}
""",
    "buffer": """import std.buffer as buffer
import std.strings as strings
fn measure(n int) int {
    var b = buffer.new()
    for i in 0..n { buffer.write_str(b, "abc,") }
    let value = unwrap(buffer.take_text(b))
    let parts = strings.split(value, ",")
    return len(value) + len(parts) + len(parts[0])
}
""",
}
DRIVER = """import std.time as time
fn main() {
    for round in 0..12 {
        let started = time.monotonic_ns()
        let checksum = measure(100000)
        print(checksum, time.monotonic_ns() - started)
    }
}
"""
CPP = {
    "map": """
long long measure(long long n) {
    std::unordered_map<long long, long long> table;
    for (long long i = 0; i < n; ++i) table[i] = (i * 7 + 5) % 1000003;
    long long sum = 0;
    for (long long i = 0; i < n; ++i) {
        auto it = table.find(i);
        if (it != table.end()) sum += it->second;
    }
    return sum;
}
""",
    "buffer": """
long long measure(long long n) {
    std::string value;
    for (long long i = 0; i < n; ++i) value.append("abc,");
    std::vector<std::string> parts;
    std::size_t begin = 0;
    for (;;) {
        const auto next = value.find(',', begin);
        parts.emplace_back(value, begin, next - begin);
        if (next == std::string::npos) break;
        begin = next + 1;
    }
    return value.size() + parts.size() + parts.front().size();
}
""",
}
CPP_DRIVER = """
int main(int argc, char** argv) {
    const auto n = argc == 2 ? std::strtoll(argv[1], nullptr, 10) : 100000LL;
    for (int repeat = 0; repeat < 12; ++repeat) {
        auto begin = std::chrono::steady_clock::now();
        const auto checksum = measure(n);
        const auto nanos = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - begin).count();
        std::cout << checksum << ' ' << nanos << '\\n';
    }
}
"""


def main():
    parser = ArgumentParser(description=__doc__)
    for name in ("reference", "host", "clang", "work"):
        parser.add_argument(f"--{name}", type=Path, required=True)
    args = parser.parse_args()
    work = args.work.resolve()
    work.mkdir(parents=True)
    reference, host, clang = (x.resolve() for x in (args.reference, args.host, args.clang))
    env = os.environ.copy()
    for name in ("HUA_NO_METHOD_JIT", "HUA_NO_NATIVE_LOOPS", "HUA_NO_REGISTER_VM"):
        env.pop(name, None)
    report = {}
    for name, source in HUA.items():
        hua = work / f"{name}.hua"
        archive = hua.with_suffix(".huab")
        imports, _, body = DRIVER.partition("fn main")
        hua.write_text(imports + source + "fn main" + body, encoding="utf-8")
        subprocess.run([host, "build", hua, "-o", archive], env=env, check=True, timeout=60)
        cpp = work / f"{name}.cpp"
        cpp.write_text("#include <chrono>\n#include <cstdlib>\n#include <iostream>\n#include <string>\n"
                       "#include <unordered_map>\n#include <vector>\n" + CPP[name] + CPP_DRIVER, encoding="utf-8")
        native = cpp.with_suffix(".exe")
        subprocess.run([clang, "-O2", "-static", cpp, "-o", native], check=True, timeout=60)
        samples = {key: [] for key in ("before", "after", "cpp", "interpreter")}
        commands = {
            "before": [reference, "run", archive, "--execution-profile", "compiler", "--report-budget"],
            "after": [host, "run", archive, "--execution-profile", "compiler", "--report-budget"],
            "cpp": [native, "100000"],
            "interpreter": [host, "run", archive, "--execution-profile", "compiler", "--report-budget"],
        }
        expected = None
        metrics = {}
        for round in range(3):
            for key in list(samples)[::(-1 if round % 2 else 1)]:
                overrides = {"HUA_NO_NATIVE_LOOPS": "1", "HUA_NO_METHOD_JIT": "1"} if key == "interpreter" else {}
                result = subprocess.run(commands[key], env=env | overrides, capture_output=True,
                                        text=True, encoding="utf-8", check=True, timeout=60)
                rows = [tuple(map(int, line.split())) for line in result.stdout.splitlines()]
                assert len(rows) == 12 and len({x for x, _ in rows}) == 1, (key, rows)
                if expected is None:
                    expected = rows[0][0]
                assert rows[0][0] == expected, (key, name, rows)
                if key != "cpp":
                    metrics[key] = json.loads(result.stderr)
                samples[key].extend(t / 1e6 for _, t in rows[2:])
        assert len({budget["steps"] for budget in metrics.values()}) == 1, metrics
        medians = {key: median(values) for key, values in samples.items()}
        report[name] = {"checksum": expected, "median_ms": medians, "vm_to_cpp": medians["after"]/medians["cpp"],
                        "metrics": metrics, "samples_ms": samples}
        (work / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        print(name, medians, report[name]["vm_to_cpp"], flush=True)


if __name__ == "__main__":
    main()
