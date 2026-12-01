import os
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HUA = Path(sys.argv[1]).resolve()
BUILD = Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else HUA.parent


def run(args, env_extra=None):
    env = os.environ.copy()
    if env_extra:
        env.update(env_extra)
    p = subprocess.run([str(HUA), *args], capture_output=True, text=True, env=env, timeout=30)
    return p.returncode, p.stdout, p.stderr


def main():
    with tempfile.TemporaryDirectory(prefix='hua-huac-test-', dir=BUILD) as td:
        root = Path(td)
        cache_dir = root / 'cache'
        env_cached = {'HUA_CACHE_DIR': str(cache_dir)}
        env_uncached = {'HUA_CACHE_DIR': str(cache_dir), 'HUA_NO_HUAC': '1'}
        env_frame = {'HUA_CACHE_DIR': str(cache_dir), 'HUA_NO_REGISTER_VM': '1'}

        # 1. Tier 1 Direct Native .huac: recursive fib + print + --report-budget exact parity
        fib_src = root / 'fib.hua'
        fib_src.write_text(
            'fn fib(n int) int {\n'
            '    if n <= 1 { return n }\n'
            '    return fib(n - 1) + fib(n - 2)\n'
            '}\n'
            'fn main() {\n'
            '    print("fib22")\n'
            '    print(fib(22))\n'
            '}\n',
            encoding='utf-8',
        )
        r_frame = run(['run', str(fib_src), '--report-budget'], env_frame)
        r_miss = run(['run', str(fib_src), '--report-budget'], env_cached)
        huac_files = list(cache_dir.glob('*.huac'))
        assert len(huac_files) == 1, f'expected 1 .huac file, got {huac_files}'
        hdr = huac_files[0].read_bytes()[:12]
        magic, ver, flags = struct.unpack('<4sII', hdr)
        assert magic == b'HUAC' and ver == 1 and (flags & 1) == 1, (magic, ver, flags)

        r_hit = run(['run', str(fib_src), '--report-budget'], env_cached)
        assert r_miss == r_hit, ('miss vs hit mismatch', r_miss, r_hit)
        assert r_hit[0] == 0 and r_hit[1] == 'fib22\n17711\n', r_hit
        assert r_hit[1] == r_frame[1], ('stdout vs frame', r_hit, r_frame)
        print('PASS 1: Tier 1 Direct Native .huac miss/hit + exact --report-budget parity')

        # 2. Multi-frame trap via .pclntab (error code + caret snippet + exact called from trace)
        trap_src = root / 'trap.hua'
        trap_src.write_text(
            'fn grow(n int) int { return n * 3037000500 }\n'
            'fn outer(n int) int { return grow(n) + 1 }\n'
            'fn main() { print(outer(3037000500)) }\n',
            encoding='utf-8',
        )
        t_frame = run(['run', str(trap_src)], env_frame)
        t_miss = run(['run', str(trap_src)], env_cached)
        t_hit = run(['run', str(trap_src)], env_cached)
        assert t_miss == t_hit == t_frame, ('trap mismatch', t_miss, t_hit, t_frame)
        assert t_hit[0] == 1 and 'error[E4002]: integer overflow' in t_hit[2] and 'called from' in t_hit[2], t_hit
        print('PASS 2: Tier 1 .pclntab cold-path diagnostic & called-from trace parity')

        # 3. Source edit invalidation (both different size and same size!)
        edit_src = root / 'edit.hua'
        edit_src.write_text('fn main() { print(100) }\n', encoding='utf-8')
        e1 = run(['run', str(edit_src)], env_cached)
        assert e1 == (0, '100\n', ''), e1
        e1_hit = run(['run', str(edit_src)], env_cached)
        assert e1_hit == (0, '100\n', ''), e1_hit
        # Wait slightly or change size, then same-size edit with bumped mtime
        time.sleep(0.05)
        edit_src.write_text('fn main() { print(200) }\n', encoding='utf-8')
        e2 = run(['run', str(edit_src)], env_cached)
        assert e2 == (0, '200\n', ''), ('same-size edit not invalidated', e2)
        edit_src.write_text('fn main() { print(123456) }\n', encoding='utf-8')
        e3 = run(['run', str(edit_src)], env_cached)
        assert e3 == (0, '123456\n', ''), ('diff-size edit not invalidated', e3)
        print('PASS 3: Source edit invalidation (same-size & diff-size)')

        # 4. Multi-module closure invalidation
        mod_helper = root / 'helper.hua'
        mod_main = root / 'app.hua'
        mod_helper.write_text('pub fn val() int { return 41 }\n', encoding='utf-8')
        mod_main.write_text('import helper\nfn main() { print(helper.val() + 1) }\n', encoding='utf-8')
        m1 = run(['run', str(mod_main)], env_cached)
        m1_hit = run(['run', str(mod_main)], env_cached)
        assert m1 == (0, '42\n', '') and m1_hit == (0, '42\n', ''), (m1, m1_hit)
        time.sleep(0.05)
        mod_helper.write_text('pub fn val() int { return 98 }\n', encoding='utf-8')
        m2 = run(['run', str(mod_main)], env_cached)
        assert m2 == (0, '99\n', ''), ('imported module edit not invalidated', m2)
        print('PASS 4: Multi-module closure invalidation')

        # 5. Corrupt / truncated .huac safe fallback & self-heal
        for f in cache_dir.glob('*.huac'):
            f.write_bytes(b'HUAC\x01\x00\x00\x00CORRUPT_DATA')
        c_res = run(['run', str(fib_src)], env_cached)
        assert c_res == (0, 'fib22\n17711\n', ''), ('corrupt fallback failed', c_res)
        c_res2 = run(['run', str(fib_src)], env_cached)
        assert c_res2 == (0, 'fib22\n17711\n', ''), ('post-heal hit failed', c_res2)
        print('PASS 5: Corrupt .huac safe fallback and self-heal')

        # 6. Tier 2 Bytecode-backed .huac (Map/Struct program not eligible for Tier 1)
        list_src = root / 'list_app.hua'
        list_src.write_text(
            'fn main() {\n'
            '    var m = map[int]int{}\n'
            '    for i in 0..10 { m[i] = i * 2 }\n'
            '    print(len(m))\n'
            '}\n',
            encoding='utf-8',
        )
        before_huab = set(cache_dir.glob('*.huac.huab'))
        l1 = run(['run', str(list_src)], env_cached)
        assert l1 == (0, '10\n', ''), ('l1 failed', l1)
        after_huab = set(cache_dir.glob('*.huac.huab'))
        assert len(after_huab - before_huab) == 1, 'expected Tier 2 .huac.huab companion file'
        l2 = run(['run', str(list_src)], env_cached)
        l_unc = run(['run', str(list_src)], env_uncached)
        assert l1 == l2 == l_unc == (0, '10\n', ''), (l1, l2, l_unc)
        print('PASS 6: Tier 2 Bytecode-backed .huac cache miss/hit parity')

        # 7. .huab input Tier 1 .huac cache
        fib_huab = root / 'fib.huab'
        b_res = run(['build', str(fib_src), '-o', str(fib_huab)], env_cached)
        assert b_res[0] == 0, b_res
        h1 = run(['run', str(fib_huab), '--report-budget'], env_cached)
        h2 = run(['run', str(fib_huab), '--report-budget'], env_cached)
        assert h1 == h2 and h1[1] == 'fib22\n17711\n', (h1, h2)
        print('PASS 7: .huab input Tier 1 .huac cache parity')

        # 8. Execution profile separation
        p_def = run(['run', str(fib_src), '--execution-profile', 'default'], env_cached)
        p_cmp = run(['run', str(fib_src), '--execution-profile', 'compiler'], env_cached)
        assert p_def == p_cmp == (0, 'fib22\n17711\n', ''), (p_def, p_cmp)
        print('PASS 8: Execution profile cache separation')

    print('huac cache tests OK (8/8)')


if __name__ == '__main__':
    main()
