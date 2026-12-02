import os
import subprocess
import sys
import tempfile
from pathlib import Path


def run(hua, *args, env):
    process = subprocess.run([str(hua), *map(str, args)], capture_output=True,
                             text=True, encoding='utf-8', env=env, timeout=30)
    return process.returncode, process.stdout, process.stderr


def main():
    hua = Path(sys.argv[1]).resolve()
    build = Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else hua.parent
    with tempfile.TemporaryDirectory(prefix='hua-huac-test-', dir=build) as td:
        root = Path(td)
        cache = root / 'cache'
        env = {**os.environ, 'HUA_CACHE_DIR': str(cache), 'HUA_NO_HUAC': '0'}
        env.pop('HUA_NO_METHOD_JIT', None)
        env.pop('HUA_NO_REGISTER_VM', None)
        helper = root / 'helper.hua'
        helper.write_text('pub fn value() int { return 41 }\n', encoding='utf-8')
        programs = {
            'scalar': ('fn main() { print(42) }\n', '42\n'),
            'modules': ('import helper\nfn main() { print(helper.value() + 1) }\n', '42\n'),
            'map': ('fn main() {\n    var m = map[int]int{}\n    m[1] = 42\n    print(unwrap(m[1]))\n}\n', '42\n'),
        }
        paths = []
        for name, (body, output) in programs.items():
            source = root / (name + '.hua')
            source.write_text(body, encoding='utf-8')
            archive = source.with_suffix('.huab')
            result = run(hua, 'build', source, '-o', archive, env=env)
            assert result[0] == 0, (source, result)
            paths.extend(((source, output), (archive, output)))
        for path, output in paths:
            assert run(hua, 'run', path, env=env) == (0, output, ''), path
        assert not cache.exists(), 'run created a persistent cache'

        cache.mkdir()
        old_entry = cache / 'legacy.huac'
        old_entry.write_bytes(b'HUAC\x01\x00\x00\x00legacy-format')
        companion = cache / 'legacy.huac.huab'
        companion.write_bytes(b'legacy companion')
        before = {p.name: p.read_bytes() for p in cache.iterdir()}
        for path, output in paths:
            assert run(hua, 'run', path, env=env) == (0, output, ''), path
        helper.write_text('pub fn value() int { return 98 }\n', encoding='utf-8')
        assert run(hua, 'run', root / 'modules.hua', env=env) == (0, '99\n', '')
        assert {p.name: p.read_bytes() for p in cache.iterdir()} == before
    print('huac cache quarantine tests OK')


if __name__ == '__main__':
    main()
