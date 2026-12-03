#!/usr/bin/env python3
"""Cross-platform Hua performance benchmark (Windows & Linux).

Runs identical workloads on both platforms:
  1. Cold start (Hua source, Hua .huab, Hua --release native binary, C++ -O2)
  2. 7 warmed compute/container/recursion kernels (median of last 9 of 13 runs)
     including fib(32) MethodJit vs interpreter (HUA_NO_METHOD_JIT=1)
  3. Concurrent HTTP/1.1 loopback server (8 clients x 50 keep-alive requests)
"""
import argparse
import json
import os
import platform
import shutil
import socket
import statistics
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

IS_WIN = os.name == "nt"
EXE_EXT = ".exe" if IS_WIN else ""


def run_cmd(cmd, env_extra=None, timeout=180):
    env = os.environ.copy()
    if env_extra:
        env.update(env_extra)
    p = subprocess.run(cmd, capture_output=True, text=True, env=env, timeout=timeout)
    if p.returncode != 0:
        raise RuntimeError(
            f"Command failed ({p.returncode}): {cmd}\nSTDOUT:\n{p.stdout}\nSTDERR:\n{p.stderr}"
        )
    return p.stdout


def bench_e2e(cmd, env_extra=None, runs=15, warmup=2):
    env = os.environ.copy()
    if env_extra:
        env.update(env_extra)
    out = ""
    for _ in range(warmup):
        p = subprocess.run(cmd, capture_output=True, text=True, env=env, timeout=60)
        assert p.returncode == 0, (cmd, p.stderr)
        out = p.stdout.strip()
    ts = []
    for _ in range(runs):
        t0 = time.perf_counter()
        p = subprocess.run(cmd, capture_output=True, text=True, env=env, timeout=60)
        dt = (time.perf_counter() - t0) * 1000.0
        assert p.returncode == 0, (cmd, p.stderr)
        ts.append(dt)
    return round(statistics.median(ts), 3), round(min(ts), 3), out


def parse_warmed_ms(stdout):
    lines = [l.strip() for l in stdout.strip().splitlines() if l.strip()]
    checksum = lines[0]
    ns_list = [int(x) for x in lines[1:]]
    warmed = [x / 1e6 for x in ns_list[-9:]]
    return round(statistics.median(warmed), 3), checksum


KERNELS = {
    "int_loop_5M": {
        "hua": r'''import std.time as time
fn kernel(n int) int {
    var acc = 0
    var i = 0
    while i < n {
        acc = (acc + (i * 3) ^ (i >> 1)) % 1000000007
        i = i + 1
    }
    return acc
}
fn main() {
    var r = 0
    while r < 13 {
        let t0 = time.monotonic_ns()
        let last = kernel(5000000)
        let dt = time.monotonic_ns() - t0
        if r == 0 { print(last) }
        print(dt)
        r = r + 1
    }
}
''',
        "cpp": r'''#include <chrono>
#include <cstdint>
#include <cstdio>
__attribute__((noinline)) int64_t kernel(int64_t n) {
    int64_t acc = 0;
    for (int64_t i = 0; i < n; ++i) {
        acc = (acc + (i * 3) ^ (i >> 1)) % 1000000007LL;
    }
    return acc;
}
int main() {
    volatile int64_t arg = 5000000;
    for (int r = 0; r < 13; ++r) {
        int64_t n = arg;
        auto t0 = std::chrono::steady_clock::now();
        volatile int64_t v = kernel(n);
        auto dt = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
        if (r == 0) std::printf("%lld\n", (long long)v);
        std::printf("%lld\n", (long long)dt);
    }
}
''',
    },
    "point_mod_2M": {
        "hua": r'''import std.time as time
struct Point {
    x int
    y int
    z int
    w int
}
fn step(p Point, i int) Point {
    return Point{
        x: (p.x + p.y + i) % 1000003,
        y: (p.y + p.z + 1) % 1000003,
        z: (p.z + p.w + 2) % 1000003,
        w: (p.w + p.x + 3) % 1000003
    }
}
fn kernel(n int) int {
    var p = Point{x: 1, y: 2, z: 3, w: 4}
    for i in 0..n {
        p = step(p, i)
    }
    return p.x + p.y + p.z + p.w
}
fn main() {
    var r = 0
    while r < 13 {
        let t0 = time.monotonic_ns()
        let v = kernel(2000000)
        let dt = time.monotonic_ns() - t0
        if r == 0 { print(v) }
        print(dt)
        r = r + 1
    }
}
''',
        "cpp": r'''#include <chrono>
#include <cstdint>
#include <cstdio>
struct Point { int64_t x, y, z, w; };
inline Point step(Point p, int64_t i) {
    return {(p.x + p.y + i) % 1000003LL, (p.y + p.z + 1) % 1000003LL,
            (p.z + p.w + 2) % 1000003LL, (p.w + p.x + 3) % 1000003LL};
}
__attribute__((noinline)) int64_t kernel(int64_t n) {
    Point p{1, 2, 3, 4};
    for (int64_t i = 0; i < n; ++i) p = step(p, i);
    return p.x + p.y + p.z + p.w;
}
int main() {
    volatile int64_t arg = 2000000;
    for (int r = 0; r < 13; ++r) {
        int64_t n = arg;
        auto t0 = std::chrono::steady_clock::now();
        volatile int64_t v = kernel(n);
        auto dt = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
        if (r == 0) std::printf("%lld\n", (long long)v);
        std::printf("%lld\n", (long long)dt);
    }
}
''',
    },
    "list_vec_300k": {
        "hua": r'''import std.time as time
import std.list as list
fn kernel(n int) int {
    let empty []int = []
    var xs = list.from_slice(empty)
    for i in 0..n {
        unwrap(list.append(xs, i * 3 + 1))
    }
    for i in 0..n {
        let v = unwrap(list.get(xs, i))
        unwrap(list.set(xs, i, v + (i & 7)))
    }
    var acc = 0
    for i in 0..n {
        acc = acc + unwrap(list.get(xs, i))
    }
    return acc
}
fn main() {
    var r = 0
    while r < 13 {
        let t0 = time.monotonic_ns()
        let v = kernel(300000)
        let dt = time.monotonic_ns() - t0
        if r == 0 { print(v) }
        print(dt)
        r = r + 1
    }
}
''',
        "cpp": r'''#include <chrono>
#include <cstdint>
#include <cstdio>
#include <vector>
__attribute__((noinline)) int64_t kernel(int64_t n) {
    std::vector<int64_t> xs;
    for (int64_t i = 0; i < n; ++i) xs.push_back(i * 3 + 1);
    for (int64_t i = 0; i < n; ++i) xs[i] = xs[i] + (i & 7);
    int64_t acc = 0;
    for (int64_t i = 0; i < n; ++i) acc += xs[i];
    return acc;
}
int main() {
    volatile int64_t arg = 300000;
    for (int r = 0; r < 13; ++r) {
        int64_t n = arg;
        auto t0 = std::chrono::steady_clock::now();
        volatile int64_t v = kernel(n);
        auto dt = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
        if (r == 0) std::printf("%lld\n", (long long)v);
        std::printf("%lld\n", (long long)dt);
    }
}
''',
    },
    "map_int_100k": {
        "hua": r'''import std.time as time
import std.maps as maps
fn kernel(n int) int {
    var m = map[int]int{}
    for i in 0..n {
        m[i] = i * 3 + 7
    }
    var acc = 0
    for i in 0..n {
        acc = acc + maps.get_or(m, i, 0)
    }
    return acc
}
fn main() {
    var r = 0
    while r < 13 {
        let t0 = time.monotonic_ns()
        let v = kernel(100000)
        let dt = time.monotonic_ns() - t0
        if r == 0 { print(v) }
        print(dt)
        r = r + 1
    }
}
''',
        "cpp": r'''#include <chrono>
#include <cstdint>
#include <cstdio>
#include <unordered_map>
__attribute__((noinline)) int64_t kernel(int64_t n) {
    std::unordered_map<int64_t, int64_t> m;
    for (int64_t i = 0; i < n; ++i) m[i] = i * 3 + 7;
    int64_t acc = 0;
    for (int64_t i = 0; i < n; ++i) {
        auto it = m.find(i);
        acc += (it != m.end() ? it->second : 0);
    }
    return acc;
}
int main() {
    volatile int64_t arg = 100000;
    for (int r = 0; r < 13; ++r) {
        int64_t n = arg;
        auto t0 = std::chrono::steady_clock::now();
        volatile int64_t v = kernel(n);
        auto dt = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
        if (r == 0) std::printf("%lld\n", (long long)v);
        std::printf("%lld\n", (long long)dt);
    }
}
''',
    },
    "map_str_50k": {
        "hua": r'''import std.time as time
import std.maps as maps
fn kernel(n int) int {
    var m = map[string]int{}
    for i in 0..n {
        m["k_" + str(i)] = i * 3 + 7
    }
    var acc = 0
    for i in 0..n {
        acc = acc + maps.get_or(m, "k_" + str(i), 0)
    }
    return acc
}
fn main() {
    var r = 0
    while r < 13 {
        let t0 = time.monotonic_ns()
        let v = kernel(50000)
        let dt = time.monotonic_ns() - t0
        if r == 0 { print(v) }
        print(dt)
        r = r + 1
    }
}
''',
        "cpp": r'''#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <unordered_map>
__attribute__((noinline)) int64_t kernel(int64_t n) {
    std::unordered_map<std::string, int64_t> m;
    for (int64_t i = 0; i < n; ++i) m["k_" + std::to_string(i)] = i * 3 + 7;
    int64_t acc = 0;
    for (int64_t i = 0; i < n; ++i) {
        auto it = m.find("k_" + std::to_string(i));
        acc += (it != m.end() ? it->second : 0);
    }
    return acc;
}
int main() {
    volatile int64_t arg = 50000;
    for (int r = 0; r < 13; ++r) {
        int64_t n = arg;
        auto t0 = std::chrono::steady_clock::now();
        volatile int64_t v = kernel(n);
        auto dt = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
        if (r == 0) std::printf("%lld\n", (long long)v);
        std::printf("%lld\n", (long long)dt);
    }
}
''',
    },
    "buf_str_100k": {
        "hua": r'''import std.time as time
import std.buffer as buffer
import std.strings as strings
fn kernel(n int) int {
    var b = buffer.new()
    for i in 0..n {
        buffer.write_str(b, "v")
        buffer.write_int(b, i)
        buffer.write_str(b, ",")
    }
    let text = unwrap(buffer.take_text(b))
    let parts = strings.split(text, ",")
    return len(parts)
}
fn main() {
    var r = 0
    while r < 13 {
        let t0 = time.monotonic_ns()
        let v = kernel(100000)
        let dt = time.monotonic_ns() - t0
        if r == 0 { print(v) }
        print(dt)
        r = r + 1
    }
}
''',
        "cpp": r'''#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
__attribute__((noinline)) int64_t kernel(int64_t n) {
    std::string b;
    for (int64_t i = 0; i < n; ++i) {
        b.push_back('v');
        b += std::to_string(i);
        b.push_back(',');
    }
    std::vector<std::string> parts;
    size_t pos = 0;
    while (true) {
        size_t next = b.find(',', pos);
        if (next == std::string::npos) { parts.emplace_back(b.substr(pos)); break; }
        parts.emplace_back(b.substr(pos, next - pos));
        pos = next + 1;
    }
    return (int64_t)parts.size();
}
int main() {
    volatile int64_t arg = 100000;
    for (int r = 0; r < 13; ++r) {
        int64_t n = arg;
        auto t0 = std::chrono::steady_clock::now();
        volatile int64_t v = kernel(n);
        auto dt = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
        if (r == 0) std::printf("%lld\n", (long long)v);
        std::printf("%lld\n", (long long)dt);
    }
}
''',
    },
    "fib_32": {
        "hua": r'''import std.time as time
fn fib(n int) int {
    if n <= 1 { return n }
    return fib(n - 1) + fib(n - 2)
}
fn main() {
    var r = 0
    while r < 13 {
        let t0 = time.monotonic_ns()
        let v = fib(32)
        let dt = time.monotonic_ns() - t0
        if r == 0 { print(v) }
        print(dt)
        r = r + 1
    }
}
''',
        "cpp": r'''#include <chrono>
#include <cstdint>
#include <cstdio>
__attribute__((noinline)) int64_t fib(int64_t n) {
    if (n <= 1) return n;
    return fib(n - 1) + fib(n - 2);
}
int main() {
    volatile int64_t arg = 32;
    for (int r = 0; r < 13; ++r) {
        int64_t n = arg;
        auto t0 = std::chrono::steady_clock::now();
        volatile int64_t v = fib(n);
        auto dt = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
        if (r == 0) std::printf("%lld\n", (long long)v);
        std::printf("%lld\n", (long long)dt);
    }
}
''',
    },
}


def bench_http_loopback(hua: Path, tmp: Path):
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]
    clients = 8
    reqs_per_client = 50
    srv_src = tmp / "http_bench_srv.hua"
    srv_huab = tmp / "http_bench_srv.huab"
    launches = "\n".join(f"    serve(acceptor, {reqs_per_client})" for _ in range(clients))
    srv_src.write_text(
        f'''import std.tcp as tcp
import std.http as http
import std.bytes as bytes
async fn serve(acceptor tcp.Acceptor, n int) {{
    let peer = unwrap(tcp.accept_shared(acceptor, 10000, 10000))
    let reader = unwrap(tcp.reader(peer))
    let writer = unwrap(tcp.writer(peer))
    let body = bytes.from_text("ok")
    var i = 0
    while i < n {{
        unwrap(http.read_request(reader, 4096, 16, 10000))
        if i + 1 < n {{
            unwrap(http.respond_keep_alive(writer, 200, map[string]string{{}}, body))
        }} else {{
            unwrap(http.respond(writer, 200, map[string]string{{}}, body))
        }}
        i = i + 1
    }}
    unwrap(tcp.close(peer))
}}
fn main() {{
    let listener = unwrap(tcp.listen("127.0.0.1", {port}, 64))
    let acceptor = unwrap(tcp.share_listener(listener))
{launches}
}}
''',
        encoding="utf-8",
    )
    run_cmd([str(hua), "build", str(srv_src), "-o", str(srv_huab)])
    latencies = []
    lock = threading.Lock()
    errors = []

    with subprocess.Popen(
        [str(hua), "run", str(srv_huab), "--execution-profile", "compiler"],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    ) as proc:
        def worker():
            try:
                deadline = time.monotonic() + 5
                while True:
                    try:
                        c = socket.create_connection(("127.0.0.1", port), timeout=5)
                        break
                    except (ConnectionRefusedError, OSError):
                        if time.monotonic() >= deadline:
                            raise
                        time.sleep(0.01)
                with c, c.makefile("rb") as f:
                    local_lat = []
                    req = b"GET /ping HTTP/1.1\r\nHost: local\r\n\r\n"
                    for _ in range(reqs_per_client):
                        t0 = time.perf_counter()
                        c.sendall(req)
                        status = f.readline()
                        assert status.startswith(b"HTTP/1.1 200 "), status
                        for line in iter(f.readline, b"\r\n"):
                            assert line
                        assert f.read(2) == b"ok"
                        local_lat.append((time.perf_counter() - t0) * 1000.0)
                    with lock:
                        latencies.extend(local_lat)
            except Exception as exc:
                with lock:
                    errors.append(repr(exc))

        t_start = time.perf_counter()
        threads = [threading.Thread(target=worker) for _ in range(clients)]
        for t in threads:
            t.start()
        for t in threads:
            t.join()
        total_s = time.perf_counter() - t_start
        out, err = proc.communicate(timeout=10)
        assert not errors, errors
        assert proc.returncode == 0, (out, err)

    latencies.sort()
    n = len(latencies)
    return {
        "clients": clients,
        "total_requests": n,
        "wall_ms": round(total_s * 1000.0, 2),
        "rps": round(n / total_s, 1),
        "p50_ms": round(latencies[int(n * 0.50)], 3),
        "p95_ms": round(latencies[int(n * 0.95)], 3),
        "p99_ms": round(latencies[min(n - 1, int(n * 0.99))], 3),
    }


def main():
    parser = argparse.ArgumentParser(description="Cross-platform Hua benchmark")
    parser.add_argument("--hua", required=True, help="Path to hua executable")
    parser.add_argument("--cxx", default=os.environ.get("HUA_CXX") or "clang++", help="C++ compiler")
    parser.add_argument("--out", default="", help="Optional path to write JSON report")
    parser.add_argument("--skip-release", action="store_true", help="Skip hua build --release")
    args = parser.parse_args()

    hua = Path(args.hua).resolve()
    assert hua.is_file(), f"hua binary not found: {hua}"
    cxx = shutil.which(args.cxx) or args.cxx

    report = {
        "platform": platform.platform(),
        "machine": platform.machine(),
        "cpu_count": os.cpu_count(),
        "cxx": run_cmd([cxx, "--version"]).splitlines()[0],
        "hua_version": run_cmd([str(hua), "version"]).strip(),
        "cold_start": {},
        "kernels": {},
        "http_loopback": {},
    }

    with tempfile.TemporaryDirectory(prefix="hua-xplat-bench-") as td:
        tmp = Path(td)

        # 1. Cold start
        hello_hua = tmp / "hello.hua"
        hello_huab = tmp / "hello.huab"
        hello_cpp = tmp / "hello.cpp"
        hello_bin = tmp / f"hello_cpp{EXE_EXT}"
        hello_hua_rel = tmp / f"hello_hua_release{EXE_EXT}"
        hello_hua.write_text('fn main() { print("42") }\n', encoding="utf-8")
        hello_cpp.write_text('#include <cstdio>\nint main(){ std::puts("42"); }\n', encoding="utf-8")
        run_cmd([str(hua), "build", str(hello_hua), "-o", str(hello_huab)])
        run_cmd([cxx, "-O2", str(hello_cpp), "-o", str(hello_bin)])
        cold = {
            "hua_src_ms": bench_e2e([str(hua), "run", str(hello_hua)]),
            "hua_huab_ms": bench_e2e([str(hua), "run", str(hello_huab)]),
        }
        if not args.skip_release:
            try:
                run_cmd([str(hua), "build", "--release", str(hello_hua), "-o", str(hello_hua_rel)])
                cold["hua_release_bin_ms"] = bench_e2e([str(hello_hua_rel)])
            except Exception as exc:
                cold["hua_release_bin_err"] = str(exc).splitlines()[0]
        cold["cpp_O2_bin_ms"] = bench_e2e([str(hello_bin)])
        report["cold_start"] = cold

        # 2. Warmed kernels
        for name, src in KERNELS.items():
            h_path = tmp / f"{name}.hua"
            b_path = tmp / f"{name}.huab"
            c_path = tmp / f"{name}.cpp"
            c_bin = tmp / f"{name}_cpp{EXE_EXT}"
            h_path.write_text(src["hua"], encoding="utf-8")
            c_path.write_text(src["cpp"], encoding="utf-8")
            run_cmd([str(hua), "build", str(h_path), "-o", str(b_path)])
            run_cmd([cxx, "-O2", str(c_path), "-o", str(c_bin)])

            cpp_ms, cpp_chk = parse_warmed_ms(run_cmd([str(c_bin)]))
            src_ms, src_chk = parse_warmed_ms(
                run_cmd([str(hua), "run", str(h_path), "--execution-profile", "compiler"])
            )
            huab_ms, huab_chk = parse_warmed_ms(
                run_cmd([str(hua), "run", str(b_path), "--execution-profile", "compiler"])
            )
            assert cpp_chk == src_chk == huab_chk, (name, cpp_chk, src_chk, huab_chk)

            entry = {
                "checksum": cpp_chk,
                "cpp_O2_ms": cpp_ms,
                "hua_src_ms": src_ms,
                "hua_huab_ms": huab_ms,
                "huab_vs_cpp": round(huab_ms / cpp_ms, 2) if cpp_ms > 0 else None,
            }
            if name == "fib_32":
                interp_ms, interp_chk = parse_warmed_ms(
                    run_cmd(
                        [str(hua), "run", str(b_path), "--execution-profile", "compiler"],
                        env_extra={"HUA_NO_METHOD_JIT": "1"},
                    )
                )
                assert interp_chk == cpp_chk
                entry["hua_interp_no_jit_ms"] = interp_ms
                entry["jit_speedup"] = round(interp_ms / huab_ms, 2) if huab_ms > 0 else None
            report["kernels"][name] = entry

        # 3. HTTP loopback
        report["http_loopback"] = bench_http_loopback(hua, tmp)

    if args.out:
        Path(args.out).write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")

    print("=== CROSS-PLATFORM PERFORMANCE REPORT ===")
    print(f"Platform: {report['platform']} | CPUs: {report['cpu_count']} | {report['cxx']}")
    print("\n[Cold Start (median ms / min ms)]")
    for k, v in report["cold_start"].items():
        if isinstance(v, (list, tuple)):
            print(f"  {k:20s}: {v[0]:6.3f} ms (min {v[1]:6.3f} ms)")
        else:
            print(f"  {k:20s}: {v}")
    print("\n[Warmed Kernels (median of last 9/13 runs)]")
    print(f"  {'Kernel':15s} | {'C++ -O2':>9s} | {'Hua Src':>9s} | {'Hua HUAB':>9s} | {'HUAB/C++':>8s}")
    for k, v in report["kernels"].items():
        ratio = f"{v['huab_vs_cpp']:7.2f}x" if v["huab_vs_cpp"] is not None else "    N/A "
        extra = (
            f" (no-JIT={v['hua_interp_no_jit_ms']}ms, {v['jit_speedup']}x)"
            if "jit_speedup" in v
            else ""
        )
        print(
            f"  {k:15s} | {v['cpp_O2_ms']:7.3f}ms | {v['hua_src_ms']:7.3f}ms | {v['hua_huab_ms']:7.3f}ms | {ratio}{extra}"
        )
    h = report["http_loopback"]
    print(f"\n[HTTP/1.1 Loopback Server ({h['clients']} clients, {h['total_requests']} reqs)]")
    print(
        f"  Throughput: {h['rps']} req/s | Wall: {h['wall_ms']} ms | "
        f"P50: {h['p50_ms']} ms | P95: {h['p95_ms']} ms | P99: {h['p99_ms']} ms"
    )
    print("BENCH_PASS")


if __name__ == "__main__":
    main()
