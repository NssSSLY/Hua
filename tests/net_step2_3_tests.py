#!/usr/bin/env python3
"""Step 2.3 verification: pure Hua std.ip + C++ std.dns (HUAB 39).

Usage:
  python tests/net_step2_3_tests.py <hua_exe> [--sdk <sdk_dir>]
"""
import argparse
import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

IP_TEST_PROGRAM = r'''import std.ip as ip
import std.error as error
import std.bytes as bytes
import std.test as test

fn expect_ip_err(res Result<ip.IpAddr, error.Value>, want_code string) {
    test.assert(is_err(res), "expected IpAddr error: " + want_code)
    let e = unwrap_err(res)
    test.equal(error.domain(e), "ip")
    test.equal(error.code(e), want_code)
}

fn expect_cidr_err(res Result<ip.Cidr, error.Value>, want_code string) {
    test.assert(is_err(res), "expected Cidr error: " + want_code)
    let e = unwrap_err(res)
    test.equal(error.domain(e), "ip")
    test.equal(error.code(e), want_code)
}

fn expect_sock_err(res Result<ip.SocketAddr, error.Value>, want_code string) {
    test.assert(is_err(res), "expected SocketAddr error: " + want_code)
    let e = unwrap_err(res)
    test.equal(error.domain(e), "ip")
    test.equal(error.code(e), want_code)
}

fn main() {
    # 1. IPv4 parse, format, bytes, compare
    let v4 = unwrap(ip.parse("127.0.0.1"))
    test.assert(v4.is_v4(), "127.0.0.1 is v4")
    test.assert(!(v4.is_v6()), "127.0.0.1 not v6")
    test.equal(v4.to_string(), "127.0.0.1")
    test.assert(v4 == unwrap(ip.from_v4(127, 0, 0, 1)), "from_v4 eq")
    let v4b = v4.to_bytes()
    test.equal(bytes.len(v4b), 4)
    test.assert(unwrap(ip.from_bytes(v4b)) == v4, "v4 bytes roundtrip")

    # Strict IPv4 rejections
    expect_ip_err(ip.parse("010.0.0.1"), "invalid_address")
    expect_ip_err(ip.parse("127.0.0.01"), "invalid_address")
    expect_ip_err(ip.parse("127.1"), "invalid_address")
    expect_ip_err(ip.parse("256.0.0.1"), "invalid_address")
    expect_ip_err(ip.parse(" 1.2.3.4"), "invalid_address")
    expect_ip_err(ip.parse(""), "invalid_address")
    expect_ip_err(ip.from_v4(1, 2, 3, 256), "invalid_address")
    expect_ip_err(ip.from_bytes(bytes.from_text("abc")), "invalid_address")

    # 2. IPv6 parse & RFC 5952 canonical formatting
    test.equal(unwrap(ip.parse("::")).to_string(), "::")
    test.equal(unwrap(ip.parse("0:0:0:0:0:0:0:1")).to_string(), "::1")
    test.equal(unwrap(ip.parse("2001:0DB8:0000:0000:0000:0000:0000:0001")).to_string(), "2001:db8::1")
    test.equal(unwrap(ip.parse("2001:db8:0:1:1:1:1:1")).to_string(), "2001:db8:0:1:1:1:1:1")
    test.equal(unwrap(ip.parse("2001:0:0:1:0:0:0:1")).to_string(), "2001:0:0:1::1")
    test.equal(unwrap(ip.parse("2001:0:0:1:1:0:0:1")).to_string(), "2001::1:1:0:0:1")
    let mapped = unwrap(ip.parse("::ffff:192.0.2.1"))
    test.equal(mapped.to_string(), "::ffff:192.0.2.1")
    test.assert(mapped.is_v6(), "mapped is v6")
    test.assert(mapped.unmap() == unwrap(ip.parse("192.0.2.1")), "unmap")
    test.assert(unwrap(ip.parse("192.0.2.1")).to_v4_mapped() == mapped, "to_v4_mapped")
    let v6b = mapped.to_bytes()
    test.equal(bytes.len(v6b), 16)
    test.assert(unwrap(ip.from_bytes(v6b)) == mapped, "v6 bytes roundtrip")

    # Strict IPv6 rejections
    expect_ip_err(ip.parse("fe80::1%eth0"), "unsupported_zone")
    expect_ip_err(ip.parse("2001::db8::1"), "invalid_address")
    expect_ip_err(ip.parse("1:2:3:4:5:6:7:8:9"), "invalid_address")

    # Ordering
    let a = unwrap(ip.parse("10.0.0.1"))
    let b = unwrap(ip.parse("10.0.0.2"))
    let v6 = unwrap(ip.parse("::1"))
    test.equal(a.compare(b), -1)
    test.equal(b.compare(a), 1)
    test.equal(a.compare(a), 0)
    test.equal(b.compare(v6), -1)

    # 3. Classification & SSRF protection
    test.assert(unwrap(ip.parse("0.0.0.0")).is_unspecified(), "v4 unspec")
    test.assert(unwrap(ip.parse("::")).is_unspecified(), "v6 unspec")
    test.assert(v4.is_loopback(), "v4 loopback")
    test.assert(v6.is_loopback(), "v6 loopback")
    test.assert(unwrap(ip.parse("10.1.2.3")).is_private(), "10/8 private")
    test.assert(unwrap(ip.parse("172.16.0.1")).is_private(), "172.16/12 private")
    test.assert(!(unwrap(ip.parse("172.32.0.1")).is_private()), "172.32 not private")
    test.assert(unwrap(ip.parse("192.168.0.1")).is_private(), "192.168/16 private")
    test.assert(unwrap(ip.parse("fd12::1")).is_private(), "ULA private")
    test.assert(unwrap(ip.parse("169.254.169.254")).is_link_local(), "AWS metadata link-local")
    test.assert(unwrap(ip.parse("fe80::1")).is_link_local(), "v6 link-local")
    test.assert(unwrap(ip.parse("224.0.0.1")).is_multicast(), "v4 multicast")
    test.assert(unwrap(ip.parse("ff02::1")).is_multicast(), "v6 multicast")
    test.assert(unwrap(ip.parse("203.0.113.5")).is_documentation(), "v4 doc")
    test.assert(unwrap(ip.parse("2001:db8::5")).is_documentation(), "v6 doc")
    test.assert(unwrap(ip.parse("100.64.0.1")).is_shared(), "CGNAT")
    test.assert(unwrap(ip.parse("8.8.8.8")).is_global(), "8.8.8.8 global")
    test.assert(unwrap(ip.parse("2606:4700:4700::1111")).is_global(), "cloudflare v6 global")
    test.assert(!(unwrap(ip.parse("::ffff:127.0.0.1")).is_global()), "v4-mapped loopback not global")
    test.assert(!(unwrap(ip.parse("::ffff:10.0.0.1")).is_global()), "v4-mapped private not global")
    test.assert(!(unwrap(ip.parse("169.254.169.254")).is_global()), "metadata not global")

    # 4. CIDR operations
    let c = unwrap(ip.parse_cidr("10.0.0.5/24"))
    test.equal(c.prefix_len(), 24)
    test.equal(c.addr().to_string(), "10.0.0.5")
    test.equal(c.network().to_string(), "10.0.0.0")
    test.equal(c.broadcast().to_string(), "10.0.0.255")
    test.equal(c.masked().to_string(), "10.0.0.0/24")
    test.assert(c.contains(unwrap(ip.parse("10.0.0.200"))), "cidr contains")
    test.assert(!(c.contains(unwrap(ip.parse("10.0.1.1")))), "cidr not contains")
    test.assert(!(c.contains(v6)), "cidr cross family false")
    test.assert(c.overlaps(unwrap(ip.parse_cidr("10.0.0.128/25"))), "cidr overlaps")
    test.assert(!(c.overlaps(unwrap(ip.parse_cidr("10.0.1.0/24")))), "cidr disjoint")
    expect_cidr_err(ip.parse_cidr_strict("10.0.0.5/24"), "non_zero_host_bits")
    test.equal(unwrap(ip.parse_cidr_strict("10.0.0.0/24")).to_string(), "10.0.0.0/24")
    expect_cidr_err(ip.parse_cidr("10.0.0.1/33"), "invalid_cidr")
    expect_cidr_err(ip.parse_cidr("10.0.0.1"), "invalid_cidr")
    expect_cidr_err(ip.parse_cidr("fe80::1%eth0/64"), "unsupported_zone")

    let c6 = unwrap(ip.parse_cidr("2001:db8::abcd/32"))
    test.equal(c6.network().to_string(), "2001:db8::")
    test.assert(c6.contains(unwrap(ip.parse("2001:db8:ffff::1"))), "v6 cidr contains")
    test.assert(!(c6.contains(unwrap(ip.parse("2001:db9::1")))), "v6 cidr not contains")

    # 5. SocketAddr
    let s4 = unwrap(ip.parse_socket_addr("127.0.0.1:8080"))
    test.equal(s4.port, 8080)
    test.equal(s4.to_string(), "127.0.0.1:8080")
    let s6 = unwrap(ip.parse_socket_addr("[2001:0db8::1]:443"))
    test.equal(s6.port, 443)
    test.equal(s6.to_string(), "[2001:db8::1]:443")
    expect_sock_err(ip.parse_socket_addr("2001:db8::1:443"), "invalid_socket_addr")
    expect_sock_err(ip.parse_socket_addr("127.0.0.1:65536"), "invalid_socket_addr")
    expect_sock_err(ip.parse_socket_addr("[fe80::1%lo]:80"), "unsupported_zone")

    print("IP_OK")
}
'''

DNS_TEST_PROGRAM = r'''import std.dns as dns
import std.ip as ip
import std.tcp as tcp
import std.error as error
import std.task as task
import std.test as test

fn expect_dns_err_list(res Result<[]string, error.Value>, want_code string) {
    test.assert(is_err(res), "expected dns error: " + want_code)
    let e = unwrap_err(res)
    test.equal(error.domain(e), "dns")
    test.equal(error.code(e), want_code)
}

fn expect_dns_err_str(res Result<string, error.Value>, want_code string) {
    test.assert(is_err(res), "expected dns str error: " + want_code)
    let e = unwrap_err(res)
    test.equal(error.domain(e), "dns")
    test.equal(error.code(e), want_code)
}

async fn resolve_in_task(host string) string {
    let addrs = unwrap(dns.lookup_v4(host, 5000))
    return addrs[0]
}

fn main() {
    # 1. Numeric IP literal fast path (TryFastSync, 0 network I/O)
    let lit4 = unwrap(dns.lookup_host("127.0.0.1", 1000))
    test.equal(len(lit4), 1)
    test.equal(lit4[0], "127.0.0.1")

    let lit4_only = unwrap(dns.lookup_v4("127.0.0.1", 1000))
    test.equal(len(lit4_only), 1)
    test.equal(lit4_only[0], "127.0.0.1")

    let lit6 = unwrap(dns.lookup_v6("0:0:0:0:0:0:0:1", 1000))
    test.equal(len(lit6), 1)
    test.equal(lit6[0], "::1")

    # Cross-family literal -> dns.not_found
    expect_dns_err_list(dns.lookup_v4("::1", 1000), "not_found")
    expect_dns_err_list(dns.lookup_v6("127.0.0.1", 1000), "not_found")

    # 2. Invalid arguments
    expect_dns_err_list(dns.lookup_host("", 1000), "invalid_argument")
    expect_dns_err_list(dns.lookup_host("bad host", 1000), "invalid_argument")
    expect_dns_err_list(dns.lookup_host("localhost:80", 1000), "invalid_argument")
    expect_dns_err_list(dns.lookup_host("http://localhost", 1000), "invalid_argument")
    expect_dns_err_list(dns.lookup_host("localhost", 0), "invalid_argument")
    expect_dns_err_list(dns.lookup_host("localhost", -5), "invalid_argument")
    expect_dns_err_list(dns.lookup_host("localhost", 86400001), "invalid_argument")
    expect_dns_err_str(dns.reverse_lookup("localhost", 1000), "invalid_argument")
    expect_dns_err_str(dns.reverse_lookup("127.0.0.1", 0), "invalid_argument")

    # 3. Real OS localhost lookup + std.ip verification + live std.tcp connect
    let addrs = unwrap(dns.lookup_host("localhost", 5000))
    test.assert(len(addrs) >= 1, "localhost resolved")
    var i = 0
    while i < len(addrs) {
        let parsed = unwrap(ip.parse(addrs[i]))
        test.assert(parsed.is_loopback(), "localhost address must be loopback")
        i = i + 1
    }

    let v4s = unwrap(dns.lookup_v4("localhost", 5000))
    test.assert(len(v4s) >= 1, "localhost v4 resolved")
    let listener = unwrap(tcp.listen(v4s[0], 0, 8))
    let port = unwrap(tcp.local_port(listener))
    test.assert(port > 0, "tcp bound resolved localhost v4")
    unwrap(tcp.close_listener(listener))

    # 4. reverse_lookup contract (either ok non-empty or dns.not_found)
    let rev = dns.reverse_lookup("127.0.0.1", 5000)
    if is_ok(rev) {
        test.assert(len(unwrap(rev)) > 0, "reverse_lookup non-empty")
    } else {
        let e = unwrap_err(rev)
        test.equal(error.domain(e), "dns")
        test.assert(error.code(e) == "not_found" || error.code(e) == "temporary", "valid reverse error")
    }

    # 5. Async task lookup
    let t1 = resolve_in_task("127.0.0.1")
    let t2 = resolve_in_task("localhost")
    let r1 = await t1
    let r2 = await t2
    test.equal(r1, "127.0.0.1")
    test.assert(unwrap(ip.parse(r2)).is_loopback(), "async localhost resolved")

    print("DNS_OK")
}
'''


def run_cmd(cmd, env=None, timeout=120):
    p = subprocess.run(cmd, capture_output=True, encoding="utf-8", env=env, timeout=timeout)
    if p.returncode != 0:
        raise RuntimeError(
            f"Command failed ({p.returncode}): {cmd}\nSTDOUT:\n{p.stdout}\nSTDERR:\n{p.stderr}"
        )
    return p.stdout


def huab_format(path: Path) -> int:
    data = path.read_bytes()
    assert data[:4] == b"HUAB", f"Not a HUAB file: {path}"
    return struct.unpack("<I", data[8:12])[0]


def stage_mini_sdk(tmp: Path) -> Path:
    mini = tmp / "mini_sdk"
    dst = mini / "src" / "std" / "ip.hua"
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(ROOT / "std" / "ip.hua", dst)
    data = dst.read_bytes()
    manifest = {
        "schema": "hua.sdk.v1",
        "source_modules": {"std.ip": "src/std/ip.hua"},
        "files": {
            "src/std/ip.hua": {
                "bytes": len(data),
                "sha256": hashlib.sha256(data).hexdigest(),
                "role": "stdlib_source",
            }
        },
    }
    (mini / "manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    return mini


def verify_five_paths(hua: Path, sdk: Path | None, mini_sdk: Path, tmp: Path, name: str,
                      source: str, expected_out: str, expect_huab_39: bool):
    src = tmp / f"{name}.hua"
    host_huab = tmp / f"{name}_host.huab"
    src.write_text(source, encoding="utf-8")

    env = os.environ.copy()
    env["HUA_HOME"] = str(sdk if sdk is not None else mini_sdk)

    # Path 1: AST interpret
    out_ast = run_cmd([str(hua), "interpret", str(src)], env=env).strip()
    assert out_ast == expected_out, (name, "AST", out_ast)

    # Path 2: Register VM run
    out_vm = run_cmd([str(hua), "run", str(src)], env=env).strip()
    assert out_vm == expected_out, (name, "VM", out_vm)

    # Path 3: Host HUAB build + check + run
    run_cmd([str(hua), "build", str(src), "-o", str(host_huab)], env=dict(env, HUA_BUILD_BACKEND="host"))
    fmt = huab_format(host_huab)
    if expect_huab_39:
        assert fmt == 39, f"Expected HUAB 39 for {name}, got {fmt}"
    else:
        assert fmt < 39, f"Expected HUAB < 39 for pure-Hua {name}, got {fmt}"
    run_cmd([str(hua), "check", str(host_huab)], env=env)
    out_huab = run_cmd([str(hua), "run", str(host_huab)], env=env).strip()
    assert out_huab == expected_out, (name, "HostHUAB", out_huab)

    # Path 4 & 5: Selfhost HUAB + Native --release (when SDK provided)
    if sdk is not None:
        sh_huab = tmp / f"{name}_selfhost.huab"
        archive_bin = sdk / "lib" / "compiler" / ("hua-archive.exe" if os.name == "nt" else "hua-archive")
        if not archive_bin.is_file() and os.name == "nt":
            raise FileNotFoundError(archive_bin)
        if archive_bin.is_file():
            receipt = run_cmd([str(archive_bin), str(src), str(sh_huab)], env=env)
            assert sh_huab.is_file(), f"Selfhost archive failed for {name}: {receipt}"
            sh_fmt = huab_format(sh_huab)
            if expect_huab_39:
                assert sh_fmt == 39, f"Expected selfhost HUAB 39 for {name}, got {sh_fmt}"
            out_sh = run_cmd([str(hua), "run", str(sh_huab)], env=env).strip()
            assert out_sh == expected_out, (name, "SelfhostHUAB", out_sh)

        if os.name == "nt" or not expect_huab_39:
            rel_bin = tmp / (f"{name}_rel.exe" if os.name == "nt" else f"{name}_rel")
            run_cmd([str(hua), "build", "--release", str(src), "-o", str(rel_bin)], env=env)
            out_rel = run_cmd([str(rel_bin)], env=env).strip()
            assert out_rel == expected_out, (name, "NativeRelease", out_rel)

    print(f"PASS {name} (HUAB format={fmt}, paths={'5' if sdk else '3'})")


def main():
    parser = argparse.ArgumentParser(description="Step 2.3 std.ip + std.dns tests")
    parser.add_argument("hua", help="Path to hua executable")
    parser.add_argument("--sdk", default="", help="Optional SDK root for 5-path verification")
    args = parser.parse_args()

    hua = Path(args.hua).resolve()
    sdk = Path(args.sdk).resolve() if args.sdk else None

    with tempfile.TemporaryDirectory(prefix="hua-step2-3-") as td:
        tmp = Path(td)
        mini_sdk = stage_mini_sdk(tmp)
        verify_five_paths(hua, sdk, mini_sdk, tmp, "ip_suite", IP_TEST_PROGRAM, "IP_OK", expect_huab_39=False)
        verify_five_paths(hua, sdk, mini_sdk, tmp, "dns_suite", DNS_TEST_PROGRAM, "DNS_OK", expect_huab_39=True)
    print("Step 2.3 std.ip + std.dns tests OK")


if __name__ == "__main__":
    main()
