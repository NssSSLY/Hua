"""Five-path differential tests for Step 1.2 std.regex PikeVM & Match (HUAB 36)."""
from pathlib import Path
import json
import os
import struct
import subprocess
import sys
import tempfile

PROGRAM = r'''
import std.regex as regex
import std.strings as strings

fn opt_str(v string?) string {
    if is_some(v) { return "S(" + unwrap(v) + ")" }
    return "NONE"
}

fn main() {
    # 1. Named groups (Option A: both (?<name>...) and (?P<name>...)) + optional unmatched vs empty match
    let p1 = unwrap(regex.compile("(?<user>[a-z]+)(?::(?P<port>\\d+))?(?:/(?<empty>[0-9]*))?"))
    print(strings.join(regex.group_names(p1), "|"))

    # Match where port is UNMATCHED (none) and empty is UNMATCHED (none)
    let m1 = regex.captures(p1, "alice")
    print(str(is_some(m1)))
    let h1 = unwrap(m1)
    print(str(regex.match_len(h1)) + ":" + opt_str(regex.match_group(h1, 0)) + ":" + opt_str(regex.match_name(h1, "user")) + ":" + opt_str(regex.match_name(h1, "port")) + ":" + opt_str(regex.match_name(h1, "empty")))
    let s0, e0, ok0 = regex.match_span(h1, 0)
    let s2, e2, ok2 = regex.match_span(h1, 2)
    print(str(s0) + "," + str(e0) + "," + str(ok0) + "|" + str(s2) + "," + str(e2) + "," + str(ok2))

    # Match where port is MATCHED and empty matched "" (S() != NONE!)
    let h2 = unwrap(regex.captures(p1, "bob:8080/"))
    print(opt_str(regex.match_name(h2, "user")) + ":" + opt_str(regex.match_name(h2, "port")) + ":" + opt_str(regex.match_name(h2, "empty")))

    # Miss -> none
    print(str(is_some(regex.captures(p1, "12345"))))

    # 2. captures_all with limit (-1, 0, 2)
    let p2 = unwrap(regex.compile("(?<k>[a-z]+)=(?<v>\\d+)"))
    let all = regex.captures_all(p2, "a=1 b=22 c=333", -1)
    var parts = ""
    for hit in all {
        parts = parts + unwrap(regex.match_name(hit, "k")) + ":" + unwrap(regex.match_name(hit, "v")) + ";"
    }
    print(parts)
    print(str(len(regex.captures_all(p2, "a=1 b=2", 0))) + "," + str(len(regex.captures_all(p2, "a=1 b=2 c=3", 2))))

    # 3. Flags: compile_with (i, m, s) + inline flags (?i:...) + error on bad flag / duplicate group name
    let pi = unwrap(regex.compile_with("hello", "i"))
    print(opt_str(regex.find(pi, "say HeLLo world")))
    let pm = unwrap(regex.compile_with("^line\\d+$", "m"))
    print(strings.join(regex.find_all(pm, "line1\nfoo\nline2", -1), "|"))
    let ps = unwrap(regex.compile_with("a.b", "s"))
    print(str(regex.is_match(ps, "a\nb")))
    let pin = unwrap(regex.compile("(?i:abc)def"))
    print(str(regex.is_match(pin, "ABCdef")) + "," + str(regex.is_match(pin, "ABCDEF")))
    print(str(is_err(regex.compile_with("a", "z"))) + "," + str(is_err(regex.compile("(?<a>x)(?<a>y)"))))

    # 4. Lazy quantifiers & word boundaries & non-capturing group
    let plazy = unwrap(regex.compile("<(.*?)>"))
    let hl = unwrap(regex.captures(plazy, "<one><two>"))
    print(unwrap(regex.match_group(hl, 1)))
    let pwb = unwrap(regex.compile("\\bcat\\b"))
    print(strings.join(regex.find_all(pwb, "cat scatter _cat cat!", -1), "|"))
    let pnc = unwrap(regex.compile("(?:ab)+([0-9]+)"))
    let hnc = unwrap(regex.captures(pnc, "abab99"))
    print(str(regex.match_len(hnc)) + ":" + unwrap(regex.match_group(hnc, 1)))

    # 5. escape
    let esc = regex.escape("a.b+c*?(d)[e]{1}^$")
    let pesc = unwrap(regex.compile(esc))
    print(str(regex.is_match(pesc, "a.b+c*?(d)[e]{1}^$")) + "," + str(regex.is_match(pesc, "axb+c*?(d)[e]{1}^$")))

    # 6. replace (literal first), replace_all (literal all), replace_expand (first), replace_all_expand (all)
    let prep = unwrap(regex.compile("(?<k>[a-z]+)=(?<v>\\d+)"))
    print(regex.replace(prep, "a=1 b=2", "$1"))
    print(regex.replace_all(prep, "a=1 b=2", "$1"))
    print(regex.replace_expand(prep, "a=1 b=2", "${v}:${k}($$$0)"))
    print(regex.replace_all_expand(prep, "a=1 b=2", "$2->$1"))

    # Complete UTF-8 scalars, quantifiers, ranges, shorthand and byte offsets.
    let unicode = "中😀é"
    let scalar = unwrap(regex.compile("."))
    print(strings.join(regex.find_all(scalar, unicode, -1), "|"))
    let u = unwrap(regex.captures(unwrap(regex.compile("(中+)(.)")), "x中中😀"))
    let s_u, e_u, ok_u = regex.match_span(u, 2)
    print(unwrap(regex.match_group(u, 1)), unwrap(regex.match_group(u, 2)), s_u, e_u, ok_u)
    print(strings.join(regex.find_all(unwrap(regex.compile("[一-龥😀é]")), unicode, -1), "|"))
    print(strings.join(regex.find_all(unwrap(regex.compile("[^é]")), unicode, -1), "|"))
    print(strings.join(regex.find_all(unwrap(regex.compile("\\W")), "a中😀", -1), "|"))
    print(regex.is_match(unwrap(regex.compile("^\\中+$")), "中中"))

    # Zero-width matches advance the search without consuming the next scalar.
    let edge = unwrap(regex.compile("^|$"))
    let zero = unwrap(regex.compile("a*?"))
    print(strings.join(regex.split(edge, "abc", -1), "|"))
    print(strings.join(regex.split(zero, "中😀", -1), "|"))
    print(strings.join(regex.split(zero, "中😀", 2), "|"))
    print(strings.join(regex.split(zero, "", -1), "|"))
    print(regex.replace_all(zero, "中😀", "-"))
    print(regex.replace_all_expand(edge, "中😀", "$$"))
    print(regex.replace_expand(zero, "中😀", "${0}!"))
    print(len(regex.captures_all(zero, "中😀", -1)))

    # 7. Linear-time ReDoS immunity check (a?^20 a^20)
    let predos = unwrap(regex.compile("a?a?a?a?a?a?a?a?a?a?a?a?a?a?a?a?a?a?a?a?aaaaaaaaaaaaaaaaaaaa"))
    print(str(regex.is_match(predos, "aaaaaaaaaaaaaaaaaaaa")))
}
'''

EXPECTED = "\n".join([
    "|user|port|empty",
    "true",
    "4:S(alice):S(alice):NONE:NONE",
    "0,5,true|0,0,false",
    "S(bob):S(8080):S()",
    "false",
    "a:1;b:22;c:333;",
    "0,2",
    "S(HeLLo)",
    "line1|line2",
    "true",
    "true,false",
    "true,true",
    "one",
    "cat|cat",
    "2:99",
    "true,false",
    "$1 b=2",
    "$1 $1",
    "1:a($a=1) b=2",
    "1->a 2->b",
    "中|😀|é",
    "中中 😀 7 11 true",
    "中|😀|é",
    "中|😀",
    "中|😀",
    "true",
    "|abc|",
    "|中|😀|",
    "|中😀",
    "|",
    "-中-😀-",
    "$中😀$",
    "!中😀",
    "3",
    "true",
]) + "\n"


def run_cmd(cmd, env=None):
    p = subprocess.run(cmd, env=env, capture_output=True, text=True, encoding="utf-8", timeout=180)
    if p.returncode != 0:
        raise SystemExit(f"Command failed ({p.returncode}): {cmd}\nSTDOUT:\n{p.stdout}\nSTDERR:\n{p.stderr}")
    return p.stdout


def main():
    hua = Path(sys.argv[1] if len(sys.argv) > 1 else "tests/build/hua.exe").resolve()
    sdk = Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else None
    with tempfile.TemporaryDirectory(prefix="hua-regex-1p2-") as td:
        work = Path(td)
        src = work / "regex_1p2.hua"
        src.write_text(PROGRAM, encoding="utf-8")

        out_ast = run_cmd([str(hua), "interpret", str(src)])
        assert out_ast == EXPECTED, f"AST mismatch:\nGOT:\n{out_ast}\nEXP:\n{EXPECTED}"

        out_vm = run_cmd([str(hua), "run", str(src)])
        assert out_vm == EXPECTED, f"VM mismatch:\nGOT:\n{out_vm}\nEXP:\n{EXPECTED}"

        host_huab = work / "host.huab"
        run_cmd([str(hua), "build", str(src), "-o", str(host_huab)])
        magic, fmt = struct.unpack("<8sI", host_huab.read_bytes()[:12])
        assert magic[:4] == b"HUAB" and fmt == 36, f"Unexpected HUAB header: {magic!r} fmt={fmt}"
        out_huab = run_cmd([str(hua), "run", str(host_huab)])
        assert out_huab == EXPECTED, f"Host HUAB mismatch:\nGOT:\n{out_huab}"

        if sdk is not None:
            env = os.environ.copy()
            env["HUA_HOME"] = str(sdk)
            sh_huab = work / "selfhost.huab"
            receipt = json.loads(run_cmd([str(sdk / "lib/compiler/hua-archive.exe"), str(src), str(sh_huab)], env=env))
            assert receipt["status"] == "ok" and receipt["format"] == 36, receipt
            out_sh = run_cmd([str(hua), "run", str(sh_huab)], env=env)
            assert out_sh == EXPECTED, f"Selfhost HUAB mismatch:\nGOT:\n{out_sh}"

            out_rel = run_cmd([str(hua), "run", "--release", str(src)], env=env)
            assert out_rel == EXPECTED, f"Native --release mismatch:\nGOT:\n{out_rel}"
            print("Step 1.2 std.regex 5-path differential OK (AST, VM, Host HUAB 36, Selfhost HUAB 36, Native --release)")
        else:
            print("Step 1.2 std.regex 3-path host differential OK (AST, VM, Host HUAB 36)")


if __name__ == "__main__":
    main()
