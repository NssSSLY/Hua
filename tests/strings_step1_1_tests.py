"""Four-path differential tests for Step 1.1 std.strings additions (16 functions, HUAB 35)."""
from pathlib import Path
import json
import os
import struct
import subprocess
import sys
import tempfile

PROGRAM = r'''
import std.strings as strings

fn join_bracket(xs []string) string {
    return "[" + strings.join(xs, "|") + "]"
}

fn main() {
    # 1. cut / cut_last
    let a1, b1, ok1 = strings.cut("k=v=w", "=")
    print(a1 + "|" + b1 + "|" + str(ok1))
    let a2, b2, ok2 = strings.cut("plain", "=")
    print(a2 + "|" + b2 + "|" + str(ok2))
    let a3, b3, ok3 = strings.cut("abc", "")
    print(a3 + "|" + b3 + "|" + str(ok3))

    let c1, d1, ok4 = strings.cut_last("a.b.c", ".")
    print(c1 + "|" + d1 + "|" + str(ok4))
    let c2, d2, ok5 = strings.cut_last("plain", ".")
    print(c2 + "|" + d2 + "|" + str(ok5))
    let c3, d3, ok6 = strings.cut_last("abc", "")
    print(c3 + "|" + d3 + "|" + str(ok6))

    # 2. strip_prefix / strip_suffix
    let sp1 = strings.strip_prefix("hello_world", "hello_")
    print(str(is_some(sp1)) + ":" + unwrap_or(sp1, "NONE"))
    let sp2 = strings.strip_prefix("hello_world", "world")
    print(str(is_some(sp2)) + ":" + unwrap_or(sp2, "NONE"))
    let sp3 = strings.strip_prefix("abc", "")
    print(str(is_some(sp3)) + ":" + unwrap_or(sp3, "NONE"))

    let ss1 = strings.strip_suffix("archive.huab", ".huab")
    print(str(is_some(ss1)) + ":" + unwrap_or(ss1, "NONE"))
    let ss2 = strings.strip_suffix("archive.huab", ".hua")
    print(str(is_some(ss2)) + ":" + unwrap_or(ss2, "NONE"))
    let ss3 = strings.strip_suffix("abc", "")
    print(str(is_some(ss3)) + ":" + unwrap_or(ss3, "NONE"))

    # 3. rsplit / rsplit_n
    print(join_bracket(strings.rsplit("a.b.c.d", ".")))
    print(join_bracket(strings.rsplit("a..b", ".")))
    print(join_bracket(strings.rsplit("", ".")))
    print(join_bracket(strings.rsplit("a中😀", "")))
    print(join_bracket(strings.rsplit("", "")))

    print(join_bracket(strings.rsplit_n("a.b.c.d", ".", 2)))
    print(join_bracket(strings.rsplit_n("a.b.c.d", ".", 1)))
    print(join_bracket(strings.rsplit_n("a.b.c.d", ".", 0)))
    print(join_bracket(strings.rsplit_n("a.b.c.d", ".", -3)))
    print(join_bracket(strings.rsplit_n("a.b.c.d", ".", 10)))
    print(join_bracket(strings.rsplit_n("a中😀b", "", 2)))
    let one = strings.rsplit_n("", "", 1)
    print(len(one), one[0] == "", len(strings.rsplit_n("", "", 2)), len(strings.rsplit_n("", ",", 2)))
    print(len(strings.rsplit_n("", "", 0)), len(strings.rsplit_n("", "", -1)), len(strings.rsplit_n("abc", "", 1)))

    # 4. splitlines
    print(join_bracket(strings.splitlines("", false)))
    print(join_bracket(strings.splitlines("a\r\nb\nc\rd\n", false)))
    print(join_bracket(strings.splitlines("a\r\nb\nc\rd", false)))
    let kept = strings.splitlines("a\r\nb\nc\r", true)
    print(str(len(kept)) + ":" + str(strings.len_bytes(kept[0])) + "," + str(strings.len_bytes(kept[1])) + "," + str(strings.len_bytes(kept[2])))

    # 5. trim_chars / trim_start_chars / trim_end_chars
    print(strings.trim_chars("...--hi--...", ".-"))
    print(strings.trim_start_chars("...--hi--...", ".-"))
    print(strings.trim_end_chars("...--hi--...", ".-"))
    print(strings.trim_chars("「【你好】」", "「」【】"))
    print(strings.trim_chars("abc", ""))
    print(strings.trim_chars("aaa", "a"))

    # 6. is_blank / is_ascii* / reverse_runes
    let vf = unwrap(strings.from_codepoints([11, 12]))
    print(str(strings.is_blank("")) + "," + str(strings.is_blank(" \t\r\n" + vf)) + "," + str(strings.is_blank(" a ")))
    print(str(strings.is_ascii("")) + "," + str(strings.is_ascii("Hello 123!")) + "," + str(strings.is_ascii("中")))
    print(str(strings.is_ascii_digit("")) + "," + str(strings.is_ascii_digit("0123456789")) + "," + str(strings.is_ascii_digit("12a")))
    print(str(strings.is_ascii_alpha("")) + "," + str(strings.is_ascii_alpha("AbCz")) + "," + str(strings.is_ascii_alpha("Ab1")))
    print(str(strings.is_ascii_alnum("")) + "," + str(strings.is_ascii_alnum("Ab09")) + "," + str(strings.is_ascii_alnum("a_1")))
    print(unwrap(strings.reverse_runes("")))
    print(unwrap(strings.reverse_runes("a中😀b")))
}
'''

EXPECTED = "\n".join([
    "k|v=w|true",
    "plain||false",
    "|abc|true",
    "a.b|c|true",
    "plain||false",
    "abc||true",
    "true:world",
    "false:NONE",
    "true:abc",
    "true:archive",
    "false:NONE",
    "true:abc",
    "[a|b|c|d]",
    "[a||b]",
    "[]",
    "[a|中|😀]",
    "[]",
    "[a.b.c|d]",
    "[a.b.c.d]",
    "[]",
    "[]",
    "[a|b|c|d]",
    "[a中😀|b]",
    "1 true 0 1",
    "0 0 1",
    "[]",
    "[a|b|c|d]",
    "[a|b|c|d]",
    "3:3,2,2",
    "hi",
    "hi--...",
    "...--hi",
    "你好",
    "abc",
    "",
    "true,true,false",
    "true,true,false",
    "false,true,false",
    "false,true,false",
    "false,true,false",
    "",
    "b😀中a",
]) + "\n"


def run_cmd(cmd, env=None):
    p = subprocess.run(cmd, env=env, capture_output=True, text=True, encoding="utf-8", timeout=180)
    if p.returncode != 0:
        raise SystemExit(f"Command failed ({p.returncode}): {cmd}\nSTDOUT:\n{p.stdout}\nSTDERR:\n{p.stderr}")
    return p.stdout


def main():
    hua = Path(sys.argv[1] if len(sys.argv) > 1 else "tests/build/hua.exe").resolve()
    sdk = Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else None
    with tempfile.TemporaryDirectory(prefix="hua-strings-1p1-") as td:
        work = Path(td)
        src = work / "strings_1p1.hua"
        src.write_text(PROGRAM, encoding="utf-8")

        # 1. Host interpret (AST)
        out_ast = run_cmd([str(hua), "interpret", str(src)])
        assert out_ast == EXPECTED, f"AST mismatch:\nGOT:\n{out_ast}\nEXP:\n{EXPECTED}"

        # 2. Host run (Register VM)
        out_vm = run_cmd([str(hua), "run", str(src)])
        assert out_vm == EXPECTED, f"VM mismatch:\nGOT:\n{out_vm}\nEXP:\n{EXPECTED}"

        # 3. Host build HUAB -> verify HUAB format version 35 -> run HUAB
        host_huab = work / "host.huab"
        run_cmd([str(hua), "build", str(src), "-o", str(host_huab)])
        magic, fmt = struct.unpack("<8sI", host_huab.read_bytes()[:12])
        assert magic[:4] == b"HUAB" and fmt == 35, f"Unexpected HUAB header: {magic!r} fmt={fmt}"
        out_huab = run_cmd([str(hua), "run", str(host_huab)])
        assert out_huab == EXPECTED, f"Host HUAB mismatch:\nGOT:\n{out_huab}"

        # 4 & 5. When SDK is provided, also verify selfhost archive HUAB + native --release!
        if sdk is not None:
            env = os.environ.copy()
            env["HUA_HOME"] = str(sdk)
            sh_huab = work / "selfhost.huab"
            receipt = json.loads(run_cmd([str(sdk / "lib/compiler/hua-archive.exe"), str(src), str(sh_huab)], env=env))
            assert receipt["status"] == "ok" and receipt["format"] == 35, receipt
            out_sh = run_cmd([str(hua), "run", str(sh_huab)], env=env)
            assert out_sh == EXPECTED, f"Selfhost HUAB mismatch:\nGOT:\n{out_sh}"

            out_rel = run_cmd([str(hua), "run", "--release", str(src)], env=env)
            assert out_rel == EXPECTED, f"Native --release mismatch:\nGOT:\n{out_rel}"
            print("Step 1.1 std.strings 5-path differential OK (AST, VM, Host HUAB 35, Selfhost HUAB 35, Native --release)")
        else:
            print("Step 1.1 std.strings 3-path host differential OK (AST, VM, Host HUAB 35)")


if __name__ == "__main__":
    main()
