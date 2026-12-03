"""Validate TCP and HTTP contracts through source and source-free HUAB."""
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time

hua, source, build = (Path(argument).resolve() for argument in sys.argv[1:4])
env = dict(os.environ, HUA_TASK_WORKERS="1")
fixtures = {
    "p2-tcp": "hua\ntrue\ntrue true\ntrue true\ntrue\n",
    "p2-http": "POST /upload localhost\n18000\nabc\n" + "true\n" * 8 + "/one /two\ntrue true\n",
    "p2-http-concurrency": "HTTP server loopback passed\n",
}


def run(*arguments):
    result = subprocess.run([str(hua), *map(str, arguments)], env=env,
                            encoding="utf-8", capture_output=True, timeout=20)
    assert result.returncode == 0, (arguments, result.returncode, result.stdout, result.stderr)
    return result


def check_idle_connections(work):
    # Eight idle reads formerly filled the shared blocking pool. The ninth
    # connection must make progress before any of the idle clients disconnects.
    idle_count = 8
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        port = probe.getsockname()[1]
    source = work / "http-idle-connections.hua"
    archive = source.with_suffix(".huab")
    launches = "\n".join("    serve(acceptor)" for _ in range(idle_count + 1))
    source.write_text(f"""import std.tcp as tcp
import std.http as http
import std.bytes as bytes
async fn serve(acceptor tcp.Acceptor) {{
    let peer = unwrap(tcp.accept_shared(acceptor,8000,8000))
    let reader = unwrap(tcp.reader(peer))
    let writer = unwrap(tcp.writer(peer))
    unwrap(http.read_request(reader,4096,16,7000))
    unwrap(http.respond_keep_alive(writer,200,map[string]string{{}},bytes.from_text("ready")))
    let idle = http.read_request(reader,4096,16,7000)
    unwrap(tcp.close(peer))
}}
fn main() {{
    let listener = unwrap(tcp.listen("127.0.0.1",{port},32))
    let acceptor = unwrap(tcp.share_listener(listener))
{launches}
}}
""", encoding="utf-8")
    run("build", source, "-o", archive)
    source.rename(source.with_suffix(".hidden"))
    listeners = []
    with subprocess.Popen([str(hua), "run", str(archive)], env=env,
                          encoding="utf-8", stdout=subprocess.PIPE, stderr=subprocess.PIPE) as server:
        try:
            for _ in range(idle_count + 1):
                deadline = time.monotonic() + 3
                while True:
                    try:
                        client = socket.create_connection(("127.0.0.1", port), timeout=2)
                        break
                    except ConnectionRefusedError:
                        if server.poll() is not None or time.monotonic() >= deadline:
                            raise
                        time.sleep(.02)
                listeners.append(client)
                with client.makefile("rb") as reply:
                    client.sendall(b"GET / HTTP/1.1\r\nHost: local\r\n\r\n")
                    assert reply.readline().startswith(b"HTTP/1.1 200 ")
                    for line in iter(reply.readline, b"\r\n"):
                        assert line
                    assert reply.read(5) == b"ready"
            for client in listeners:
                client.close()
            stdout, stderr = server.communicate(timeout=4)
            assert server.returncode == 0, (stdout, stderr)
        finally:
            for client in listeners:
                client.close()
            if server.poll() is None:
                server.kill()


with tempfile.TemporaryDirectory(prefix="hua-p2-network-", dir=build) as folder:
    work = Path(folder)
    for name, expected in fixtures.items():
        original = source / "tests" / "fixtures" / (name + ".hua")
        entry = work / original.name
        entry.write_bytes(original.read_bytes())
        archive = work / (name + ".huab")
        for engine in ("interpret", "run"):
            result = run(engine, entry)
            assert result.stdout == expected, (name, engine, result.stdout, result.stderr)
        run("build", entry, "-o", archive)
        entry.rename(entry.with_suffix(".hidden"))
        result = run("run", archive)
        assert result.stdout == expected, (name, "HUAB", result.stdout, result.stderr)
    check_idle_connections(work)
print("P2 TCP and HTTP contracts passed on interpreter, source VM and HUAB")
