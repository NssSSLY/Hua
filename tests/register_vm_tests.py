# R1 typed register execution: every program must behave exactly as on the frame-based
# path (HUA_NO_REGISTER_VM=1): same stdout, same diagnostics with the same "called from"
# traces, same exit code. Cases marked `fast` must actually take the register path, which
# shows as a different budget step count (D4: register instructions are counted).
import json, os, pathlib, platform, re, subprocess, sys, tempfile
hua = pathlib.Path(sys.argv[1]).resolve()
work = pathlib.Path(tempfile.mkdtemp(prefix='hua-register-vm-', dir=sys.argv[3] if len(sys.argv) > 3 else None))
checks = 0
x64 = platform.machine().lower() in ('amd64', 'x86_64')
call_limit = 1024 if os.name == 'nt' else 128

def run(path, frame, extra=(), native_loop=True, method_jit=True, path_counts=None):
    env = dict(os.environ)
    if method_jit: env.pop('HUA_NO_METHOD_JIT', None)
    else: env['HUA_NO_METHOD_JIT'] = '1'
    if frame: env['HUA_NO_REGISTER_VM'] = '1'
    else: env.pop('HUA_NO_REGISTER_VM', None)
    if native_loop: env.pop('HUA_NO_NATIVE_LOOPS', None)
    else: env['HUA_NO_NATIVE_LOOPS'] = '1'
    p = subprocess.run([str(hua), 'run', str(path), '--report-budget', *extra], capture_output=True, text=True, encoding='utf-8', env=env, timeout=120)
    budget = [l for l in p.stderr.splitlines() if l.startswith('{"schema":"hua.execution.budget')]
    metrics = json.loads(budget[-1]) if budget else {}
    if x64 and path_counts is not None:
        for name, ran in path_counts.items():
            assert (metrics[name] > 0) == ran, (path, name, metrics)
    steps = metrics.get('steps')
    stderr = '\n'.join(l for l in p.stderr.splitlines() if not l.startswith('{"schema":"hua.execution.budget'))
    return p.returncode, p.stdout, stderr, steps
def case(name, source, fast=True, extra=(), archive=False):
    global checks
    path = work / (name + '.hua'); path.write_text(source, encoding='utf-8', newline='\n')
    a = run(path, False, extra); b = run(path, True, extra)
    assert a[:3] == b[:3], (name, 'register', a[:3], 'frame', b[:3])
    if fast: assert a[3] != b[3], (name, 'register path not taken', a[3], b[3])
    if archive:
        packaged = path.with_suffix('.huab')
        subprocess.run([str(hua), 'build', str(path), '-o', str(packaged)], check=True,
                       capture_output=True, timeout=120)
        for frame, expected in ((False, a), (True, b)):
            actual = run(packaged, frame, extra)
            assert actual == expected, (name, 'HUAB', frame, expected, actual)

    checks += 1
    return a

def method_budget_case(name, body, stdout, line, column):
    global checks
    path = work / (name + '.hua')
    path.write_text(body, encoding='utf-8', newline='\n')
    expected = run(path, False, native_loop=False, method_jit=False,
                   path_counts={'method_jit_entries': False})
    assert expected[0] == 1 and 'error[E4099]' in expected[2], (name, expected)
    assert expected[1] == stdout and expected[3] == 1000001, (name, expected)
    assert f'{path}:{line}:{column}' in expected[2], (name, expected)
    assert run(path, False, native_loop=False, path_counts={'method_jit_entries': True}) == expected, (name, expected)
    archive = path.with_suffix('.huab')
    subprocess.run([str(hua), 'build', str(path), '-o', str(archive)], check=True,
                   capture_output=True, timeout=120)
    assert run(archive, False, native_loop=False, method_jit=False) == expected, (name, archive)
    assert run(archive, False, native_loop=False, path_counts={'method_jit_entries': True}) == expected, (name, archive)
    checks += 1


method_budget_case('method_budget_mid_block', '''fn inc(n int) int { return n + 1 }
fn main() {
    var s = 0
    for i in 0..200000 {
        s = inc(s)
        s = s + i % 3
    }
    print(s)
}
''', '', 6, 17)

method_budget_case('method_budget_preserves_print', '''fn inc(n int) int { return n + 1 }
fn main() {
    var s = 0
    for i in 0..200000 {
        s = inc(s)
        if i % 20000 == 0 { print(i) }
        s = s + i % 3
    }
    print(s)
}
''', '0\n20000\n40000\n60000\n', 6, 12)


for name, op in (('minimum_int_remainder', '%'), ('minimum_int_divide', '//')):
    source = work / (name + '.hua')
    source.write_text(f"""fn calculate(x int, y int) int {{ return x {op} y }}
fn main() {{ print(calculate(-9223372036854775807 - 1, -1)) }}
""", encoding='utf-8', newline='\n')
    archive = source.with_suffix('.huab')
    subprocess.run([str(hua), 'build', str(source), '-o', str(archive)], check=True,
                   capture_output=True, timeout=120)
    for path in (source, archive):
        expected = run(path, False, native_loop=False, method_jit=False)
        if op == '%':
            assert expected[:3] == (0, '0\n', ''), (path, expected)
        else:
            assert expected[0] == 1 and 'error[E4002]: integer division overflow' in expected[2], (path, expected)
        assert run(path, True)[:3] == expected[:3], (path, expected)
        assert run(path, False, native_loop=False, path_counts={'method_jit_entries': True}) == expected
    checks += 1


def compiled_loop_case(name, text, options=(), diagnostic=None, path_counts=None):
    global checks
    source = work / (name + '.hua')
    archive = source.with_suffix('.huab')
    source.write_text(text, encoding='utf-8', newline='\n')
    subprocess.run([str(hua), 'build', str(source), '-o', str(archive)], check=True,
                   capture_output=True, timeout=120)
    expected = run(source, False, options, native_loop=False)
    for path in (source, archive):
        assert run(path, False, options, path_counts=path_counts) == expected, (name, path, expected)
        assert run(path, False, options, native_loop=False) == expected, (name,path)
    if diagnostic:
        assert expected[0] == 1 and diagnostic in expected[2], (name,expected)
    else:
        assert expected[0] == 0, (name,expected)
    checks += 1


compiled_loop_case('native_loop_signed_divisors_and_odd_exit', """fn calculate(seed int) int {
    var i = 0
    var total = seed
    while i < 9001 {
        if (i & 1) == 0 { total += seed // 3 }
        else { total += seed % 3 }
        i += 1
    }
    return total
}
fn main() { print(calculate(-19),calculate(17)) }
""")
compiled_loop_case('native_loop_late_overflow', """fn calculate() int {
    var i = 0
    var total = 0
    while i < 15000 {
        if i == 6000 { total = 9223372036854775807 }
        total += 1
        i += 1
    }
    return total
}
fn main() { print(calculate()) }
""", diagnostic='E4002')
compiled_loop_case('native_loop_exact_default_budget', """fn calculate() int {
    var i = 0
    var total = 0
    while i < 500000 {
        total += i
        i += 1
    }
    return total
}
fn main() { print(calculate()) }
""", diagnostic='E4099')


case('loop', '''fn main() {
    var i = 0
    while i < 1000 { i += 1 }
    print(i)
}
''')
case('positive_constant_divisor', """fn segment(x int) {
    print(x//2,x%2,x//3,x%3,x//97,x%97,x//100003,x%100003,
          x//9223372036854775807,x%9223372036854775807)
}
fn main() {
    segment(-9223372036854775807-1)
    segment(-9223372036854775807)
    segment(-100004)
    segment(-3)
    segment(-2)
    segment(-1)
    segment(0)
    segment(1)
    segment(2)
    segment(3)
    segment(100004)
    segment(9223372036854775807)
}
""",archive=True)

case('arith_range', '''fn main() {
    var total = 0
    for i in 0..2000 { total = (total + i * 3) % 1000003 }
    var down = 0
    for j in 10..=0 { down += 1 }
    print(total, down)
}
''')
case('fib', '''fn fib(n int) int {
    if n < 2 { return n }
    return fib(n-1) + fib(n-2)
}
fn main() { print(fib(15)) }
''')
case('int_ops', '''fn f(a int, b int) int { return a // b * 1000 + a % b }
fn main() {
    print(f(7, 2), f(-7, 2), f(7, -2), f(-7, -2))
    print(7 / 2, -7 // 2, -7 % 3, 2 ** 10)
    print(1 < 2, 2 <= 2, 3 > 4, 4 >= 5, 5 == 5, 5 != 6)
    let m = -9223372036854775807 - 1
    print(m, m + 1, -(m + 1))
}
''')
case('float_ops', '''fn h(x float, y float) float { return x * y + x / y - y }
fn main() {
    var x float = 1
    x += 0.5
    print(h(x, 2.0), h(-3.25, 0.5), x < 2.0, x == 1.5, -x)
    let k float = 3
    print(k / 2.0, k * 2.5 - 1.0)
}
''')
case('bools', '''fn both(a bool, b bool) bool { return a == b }
fn main() {
    var n = 0
    var flag = false
    while n < 10 && !flag {
        n += 1
        if n == 7 || n > 100 { flag = true }
    }
    print(n, flag, both(true, false), !!flag, flag != false)
}
''')
case('shadow_break', '''fn pick(n int) int {
    var found = -1
    for i in 0..n {
        let n2 = i * i
        if n2 > 50 {
            found = i
            break
        }
        if i % 2 == 0 { continue }
    }
    {
        let found2 = found + 1
        found = found2
    }
    return found
}
fn main() { print(pick(100), pick(3)) }
''')
case('nested_calls_void', '''fn show(a int, b float, c bool) {
    print(a, b, c)
}
fn twice(x int) int { return x + x }
fn main() {
    show(twice(21), 0.25, twice(2) == 4)
    var i = 0
    while i < 3 {
        show(i, 1.5, i == 1)
        i += 1
    }
}
''')
# Errors: same diagnostic, location and call trace on both paths.
case('overflow_trace', '''fn grow(n int) int { return n * 3037000500 }
fn outer(n int) int { return grow(n) + 1 }
fn main() { print(outer(3037000500)) }
''')
case('div_zero', '''fn d(a int, b int) int { return a // b }
fn main() {
    print(d(10, 3))
    print(d(1, 0))
}
''')
case('mod_zero', '''fn main() {
    var z = 0
    print(5 % z)
}
''')
case('neg_min', '''fn neg(x int) int { return -x }
fn main() {
    let m = -9223372036854775807 - 1
    print(neg(m))
}
''')
case('float_overflow', '''fn big(x float) float { return x * x }
fn main() { print(big(1e200)) }
''')
case('float_div_zero', '''fn main() {
    var z = 0.0
    print(1.0 / z)
}
''')
case('add_assign_overflow', '''fn main() {
    var x = 9223372036854775807
    x += 1
    print(x)
}
''')
case('range_zero_step', '''fn main() {
    var n = 0
    for i in 0..10 { n += i }
    print(n)
}
''')
case('depth_limit', '''fn down(n int) int {
    if n == 0 { return 0 }
    return down(n - 1) + 1
}
fn main() { print(down(10), down(100000)) }
''')
case('step_limit', '''fn main() {
    var i = 0
    while true { i += 1 }
}
''', fast=False, extra=('--execution-profile', 'default'))  # both stop at the limit
# Not in the subset (strings, slices, structs): the frame path runs, results unchanged.
case('fallback', '''struct P { x int }
fn get(p P) int { return p.x }
fn label(n int) string { return "n=" + str(n) }
fn main() {
    print(get(P{x: 4}), label(3))
    var xs = [1, 2, 3]
    var s = 0
    for v in xs { s += v }
    print(s)
}
''', fast=False)
case('mixed', '''fn sq(n int) int { return n * n }
fn label(n int) string { return "v" + str(sq(n)) }
fn main() {
    var total = 0
    for i in 0..100 { total += sq(i) }
    print(total, label(7))
}
''', fast=False)
# R2: Value registers. Structs, strings, slices, maps, Result, std calls, loops over
# collections, map index writes, `mut` handle parameters, and errors inside value
# operations with their traces.
case('structs', '''struct In { n int
    tags []string }
struct S { a In
    k int
    label string }
fn read(s S) int { return s.k + s.a.n + len(s.a.tags) }
fn make(n int) S { return S{a: In{n: n, tags: ["x", "y"]}, k: n * 2, label: "s" + str(n)} }
fn main() {
    var x = make(3)
    let y = x
    x.k = 100
    print(read(x), read(y), x.label, y.a.tags, x.a.n == y.a.n)
}
''', fast=False)
case('strings_slices', '''import std.strings as strings
fn words(text string) int {
    var n = 0
    for w in strings.split(text, " ") {
        if strings.starts_with(w, "a") || len(w) > 4 { n += 1 }
    }
    return n
}
fn total(xs []int) int {
    var s = 0
    for i, v in xs { s += v * i }
    return s + xs[0] + xs[len(xs) - 1]
}
fn main() {
    print(words("an apple and a banana tree"), total([3, 1, 4, 1, 5]))
    let parts = ["a", "b"]
    print(parts[1] + parts[0], strings.replace("aXbX", "X", "-"))
}
''')
case('maps', '''fn count(words []string) map[string]int {
    var m = map[string]int{}
    for w in words {
        if has(m, w) { m[w] += 1 } else { m[w] = 1 }
    }
    return m
}
fn main() {
    let m = count(["b", "a", "b", "c", "b"])
    var keys = ""
    var sum = 0
    for k, v in m {
        keys = keys + k
        sum += v
    }
    print(m, keys, sum, m["b"])
}
''')
case('result_propagate', '''fn parse(n int) Result<int> {
    if n < 0 { return err("negative") }
    return ok(n * 10)
}
fn twice(n int) Result<int> {
    let a = parse(n)?
    let b = parse(a - 5)?
    return ok(a + b)
}
fn main() {
    print(twice(2), twice(-1), twice(0), is_ok(twice(1)), unwrap_or(twice(-3), 7))
}
''')
case('lists_mut', '''import std.list as list
fn fill(xs mut List<int>, n int) {
    for i in 0..n { list.append(xs, i * i) }
}
fn sum(xs List<int>) int {
    var s = 0
    for v in list.snapshot(xs) { s += v }
    return s
}
fn main() {
    var xs = list.from_slice([1])
    fill(xs, 5)
    print(list.len(xs), sum(xs), unwrap(list.get(xs, 2)))
}
''')
case('buffer_mut', '''import std.buffer as buffer
fn put(mut out Buffer, value int) {
    buffer.write_int(out, value % 256)
}
fn main() {
    var out = buffer.new()
    for i in 0..10 { put(out, i * 37) }
    print(buffer.len(out))
}
''')
case('bool_value_merge', '''import std.strings as strings
fn check(a int, text string) bool {
    return a > 0 && strings.contains(text, "x") || a == -1
}
fn main() { print(check(1, "xy"), check(1, "y"), check(-1, ""), check(0, "x")) }
''')
case('value_errors', '''fn pick(xs []int, i int) int { return xs[i] }
fn outer(xs []int) int { return pick(xs, 5) + 1 }
fn main() { print(outer([1, 2, 3])) }
''')
case('map_missing', '''fn get(m map[string]int, k string) int { return unwrap(m[k]) + 1 }
fn main() {
    let m = map[string]int{"a": 1}
    print(get(m, "a"))
    print(get(m, "zz"))
}
''')
case('unwrap_err_trace', '''fn bad() Result<int> { return err("boom") }
fn use(n int) int { return unwrap(bad()) + n }
fn main() { print(use(1)) }
''')
assert case('bitwise_i64', '''fn bits(x int, y int) {
    print(x & y, x | y, x ^ y)
}
fn main() {
    let min = -9223372036854775807 - 1
    var x = -1
    x = x << 63
    var y = -9
    y = y >> 2
    bits(-8, 3)
    print(x, y, 0 << 63, min << 0, min >> 63)
}
''', archive=True)[1] == '0 -5 -5\n-9223372036854775808 -3 0 -9223372036854775808 -1\n'
for name, expr, code in (
    ('shift_negative', 'x >> n', 'E4005'),
    ('shift_width', 'x << n', 'E4005'),
    ('shift_positive_overflow', 'x << n', 'E4002'),
    ('shift_negative_overflow', 'x << n', 'E4002'),
):
    x, n = {'shift_negative': (0, -1), 'shift_width': (0, 64),
            'shift_positive_overflow': (1, 63), 'shift_negative_overflow': (-3, 62)}[name]
    error = case(name, f'''fn shift(x int, n int) int {{ return {expr} }}
fn main() {{ print(shift({x}, {n})) }}
''', archive=True)
    assert error[0] == 1 and code in error[2], error

assert case('packed_scalar_record', '''struct Cell {
    x int
    ready bool
    weight float
}
fn create(x int, ready bool) Cell {
    return Cell { weight: 3, ready: ready, x: x }
}
fn score(c Cell) float {
    if c.ready { return float(c.x) + c.weight }
    return 0.0
}
fn main() {
    var c = create(7, true)
    let saved = c
    c = Cell { x: 8, ready: false, weight: 9.5 }
    print(score(saved), score(c), saved.x, c.x)
}
''', archive=True)[1] == '10 0 7 8\n'

assert case('packed_record_aliases', '''struct Cell { x int }
struct Outer { child Cell }
fn Cell.add(n int) { self.x += n }
fn increment(mut c Cell) { c.x += 1 }
fn create(n int) Cell { return Cell { x: n } }
fn main() {
    var c = create(3)
    let saved = c
    let method = c.add
    method(5)
    increment(c)
    var outer = Outer { child: c }
    outer.child.add(2)
    print(saved.x, c.x, outer.child.x)
}
''', fast=False, archive=True)[1] == '3 9 11\n'
compiled_loop_case('native_loop_point_range_and_call', """struct Point {
    x int
    y int
    z int
    ok bool
}
fn step(p Point, k int) Point {
    return Point {
        x: (p.x + k) % 1000003,
        y: (p.y + p.x) % 1000003,
        z: (p.z ^ k) & 1048575,
        ok: !p.ok
    }
}
fn run_for(n int) int {
    var p = Point { x: 1, y: 2, z: 3, ok: true }
    let saved = p
    for i in 0..n {
        p = step(p, i)
    }
    var bonus = 0
    if p.ok { bonus = 1 }
    return p.x + p.y + p.z + bonus + saved.x + saved.y + saved.z
}
fn run_while(n int) int {
    var p = Point { x: 1, y: 2, z: 3, ok: true }
    let saved = p
    var i = 0
    while i < n {
        p = step(p, i)
        i += 1
    }
    var bonus = 0
    if p.ok { bonus = 1 }
    return p.x + p.y + p.z + bonus + saved.x + saved.y + saved.z
}
fn main() { print(run_for(9001), run_while(9001), run_for(9002) == run_while(9002)) }
""", options=('--execution-profile', 'compiler'))

compiled_loop_case('native_loop_point_nested_calls', """struct Vec2 { a int
    b int }
fn bump(v Vec2, k int) Vec2 { return Vec2 { a: (v.a + k) & 65535, b: (v.b - v.a) & 65535 } }
fn advance(v Vec2, k int) Vec2 { return bump(Vec2 { a: v.a ^ 7, b: v.b + 1 }, k) }
fn main() {
    var v = Vec2 { a: 3, b: 5 }
    for i in 0..6001 {
        v = advance(v, i)
    }
    print(v.a, v.b)
}
""", options=('--execution-profile', 'compiler'))

compiled_loop_case('native_loop_point_late_overflow', """struct Pair { a int
    b int }
fn add_pair(p Pair, k int) Pair {
    if k == 5000 { return Pair { a: p.a + 9223372036854775807, b: p.b } }
    return Pair { a: (p.a + 1) & 1023, b: (p.b + k) & 1023 }
}
fn work() int {
    var p = Pair { a: 1, b: 2 }
    for i in 0..6000 {
        p = add_pair(p, i)
    }
    return p.a + p.b
}
fn main() { print(work()) }
""", options=('--execution-profile', 'compiler'), diagnostic='E4002')

compiled_loop_case('native_loop_point_budget_limit', """struct Pair { a int
    b int }
fn step(p Pair, k int) Pair { return Pair { a: (p.a + k) & 65535, b: (p.b ^ k) & 65535 } }
fn work() int {
    var p = Pair { a: 1, b: 2 }
    for i in 0..200000 {
        p = step(p, i)
    }
    return p.a + p.b
}
fn main() { print(work()) }
""", options=('--execution-profile', 'default'), diagnostic='E4099')

compiled_loop_case('native_loop_point_call_depth_limit', """struct Pair { a int
    b int }
fn step(p Pair, k int) Pair { return Pair { a: (p.a + k) & 65535, b: (p.b ^ k) & 65535 } }
fn hot(n int) int {
    var p = Pair { a: 1, b: 2 }
    for i in 0..n {
        p = step(p, i)
    }
    return p.a + p.b
}
fn dive(d int) int {
    if d == 0 { return hot(5000) }
    return dive(d - 1)
}
fn main() {
    let warm = hot(5000)
    print(warm, dive(DEPTH))
}
""".replace('DEPTH', str(call_limit - 2)), options=('--execution-profile', 'compiler'), diagnostic='E4099')

compiled_loop_case('native_loop_list_append_update_sum', """import std.list as list
fn kernel(n int) int {
    let empty []int = []
    var xs = list.from_slice(empty)
    for i in 0..n {
        unwrap(list.append(xs, (i * 17 + 3) % 1000003))
    }
    for i in 0..n {
        let v = unwrap(list.get(xs, i))
        unwrap(list.set(xs, i, v + (i & 255)))
    }
    var acc = 0
    for i in 0..n {
        acc = (acc + unwrap(list.get(xs, i))) % 1000000007
    }
    return acc + list.len(xs)
}
fn main() { print(kernel(5001), kernel(5002)) }
""", options=('--execution-profile', 'compiler'))

compiled_loop_case('native_loop_list_limit_exceeded', """import std.list as list
fn fill(xs mut List<int>, n int) int {
    for i in 0..n {
        unwrap(list.append(xs, i))
    }
    return list.len(xs)
}
fn main() {
    let empty []int = []
    var xs = list.from_slice(empty)
    fill(xs, 999500)
    print(fill(xs, 1000))
}
""", options=('--execution-profile', 'compiler'), diagnostic='E4009')

compiled_loop_case('native_loop_list_oob_deopt', """import std.list as list
fn sum_oob(xs List<int>, n int) int {
    var acc = 0
    for i in 0..n {
        acc = (acc + unwrap(list.get(xs, i))) % 1000000007
    }
    return acc
}
fn main() {
    let empty []int = []
    var xs = list.from_slice(empty)
    for i in 0..1000 { unwrap(list.append(xs, i)) }
    print(sum_oob(xs, 1500))
}
""", options=('--execution-profile', 'compiler'), diagnostic='E4009')

compiled_loop_case('native_loop_list_late_overflow', """import std.list as list
fn mutate_overflow(xs mut List<int>, n int) int {
    for i in 0..n {
        let v = unwrap(list.get(xs, i))
        unwrap(list.set(xs, i, v + (i & 255)))
    }
    return list.len(xs)
}
fn main() {
    let empty []int = []
    var xs = list.from_slice(empty)
    for i in 0..2000 { unwrap(list.append(xs, i)) }
    unwrap(list.set(xs, 1500, 9223372036854775807))
    print(mutate_overflow(xs, 2000))
}
""", options=('--execution-profile', 'compiler'), diagnostic='E4002')

compiled_loop_case('native_loop_list_alias_guard', """import std.list as list
fn mix(a mut List<int>, b List<int>, n int) int {
    for i in 0..n {
        let v = unwrap(list.get(b, i))
        unwrap(list.set(a, i, v + 1))
    }
    var s = 0
    for i in 0..n { s += unwrap(list.get(b, i)) }
    return s
}
fn main() {
    let empty []int = []
    var xs = list.from_slice(empty)
    for i in 0..1200 { unwrap(list.append(xs, i)) }
    print(mix(xs, xs, 1200))
}
""", options=('--execution-profile', 'compiler'))

compiled_loop_case('native_loop_map_string_keys', """import std.maps as maps
import std.strings as strings
fn kernel(n int) int {
    var m = map[string]int{}
    for i in 0..n {
        let k = "k" + strings.format_int(i, 10)
        m[k] = i * 3 + 1
    }
    var acc = 0
    for i in 0..n {
        let k = "k" + strings.format_int(i, 10)
        if has(m, k) {
            acc = (acc + unwrap(m[k])) % 1000000007
        }
        acc = (acc + maps.get_or(m, "missing" + strings.format_int(i, 10), 7)) % 1000000007
    }
    return acc
}
fn main() { print(kernel(1200), kernel(1201)) }
""", options=('--execution-profile', 'compiler'))

compiled_loop_case('native_loop_map_int_keys', """import std.maps as maps
fn kernel(n int) int {
    var m = map[int]int{}
    for i in 0..n {
        m[i] = (i * 7 + 5) % 1000003
    }
    var acc = 0
    for i in 0..n {
        if has(m, i) {
            acc = (acc + maps.get_or(m, i, 0) + unwrap(m[i])) % 1000000007
        }
    }
    return acc
}
fn main() { print(kernel(1200), kernel(1201)) }
""", options=('--execution-profile', 'compiler'))

compiled_loop_case('native_loop_map_missing_unwrap', """import std.strings as strings
fn kernel(n int) int {
    var m = map[string]int{}
    for i in 0..500 {
        m["k" + strings.format_int(i, 10)] = i
    }
    var acc = 0
    for i in 0..n {
        acc += unwrap(m["k" + strings.format_int(i, 10)])
    }
    return acc
}
fn main() { print(kernel(800)) }
""", options=('--execution-profile', 'compiler'), diagnostic='E4009')

compiled_loop_case('native_loop_buffer_write', """import std.buffer as buffer
fn build(n int) int {
    var b = buffer.new()
    for i in 0..n {
        buffer.write_str(b, "v=")
        buffer.write_int(b, i)
        buffer.write_str(b, ",")
    }
    let s = unwrap(buffer.take_text(b))
    return len(s)
}
fn main() { print(build(1200), build(1201)) }
""", options=('--execution-profile', 'compiler'))

compiled_loop_case('native_loop_buffer_one_write', """import std.buffer as buffer
fn main() {
    var b = buffer.new()
    for i in 0..1200 { buffer.write_str(b, "a") }
    print(len(unwrap(buffer.take_text(b))))
}
""", path_counts={'native_loop_entries': True})

compiled_loop_case('native_loop_no_replay_after_buffer_write', """import std.buffer as buffer
fn main() {
    var b = buffer.new()
    for i in 0..1200 {
        buffer.write_str(b, "a")
        buffer.write_int(b, i)
    }
    print(len(unwrap(buffer.take_text(b))))
}
""", path_counts={'native_loop_entries': False})

if os.name == 'nt':
    deep = """fn down(n int) int {
    if n == 0 { return 0 }
    return 1 + down(n - 1)
}
fn main() { print(down(DEPTH)) }
"""
    for n in (500, call_limit - 2, call_limit - 1):
        name = f'deep_{n}'
        result = case(name, deep.replace('DEPTH', str(n)), archive=True)
        source = work / (name + '.hua')
        assert run(source, False, method_jit=False) == result
        if n == call_limit - 1:
            assert result[0] == 1 and f'function call depth limit exceeded ({call_limit})' in result[2], result
        else:
            assert result[:2] == (0, f'{n}\n'), result

compiled_loop_case('native_loop_batch_constant_buffer_writes', """import std.buffer as buffer
fn main() {
    var b = buffer.new()
    buffer.write_str(b, "prefix")
    for i in 0..1200 {
        buffer.write_str(b, "ab")
        buffer.write_str(b, ",")
    }
    let out = unwrap(buffer.take_text(b))
    print(len(out), unwrap(buffer.take_text(b)))
}
""", path_counts={'native_loop_entries': True})

flat_reads = case('flat_scalar_reads_preserve_order_and_misses', """import std.maps as maps
fn main() {
    var data = map[int]int{}
    data[3] = 15
    data[-7] = 44
    data[0] = 9
    print(has(data, 3), has(data, 99), unwrap(data[-7]), maps.get_or(data, 99, -2))
    print(delete(data, 0), maps.get_or(data, 0, 7))
    for k, v in data { print(k, v) }
}
""", fast=False, archive=True)
assert flat_reads[:2] == (0, 'true false 44 -2\ntrue 7\n-7 44\n3 15\n'), flat_reads

print(f'register VM differential OK ({checks} programs)')
