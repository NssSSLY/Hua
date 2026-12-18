"""Build a portable Hua reference from the checkout. Python 3.10+, no packages."""
from pathlib import Path
import json
import re
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]


def read(path):
    return (ROOT / path).read_text(encoding="utf-8-sig")


manifest = json.loads(read("selfhost/stdlib_manifest.json"))
docs = read("docs/标准库与内建接口.md")
rows, purposes, core, errors = {}, {}, {}, {}
section = ""
for line in docs.splitlines():
    if line.startswith("### "):
        m = re.match(r"### (std\.\w+)", line)
        section = m[1] if m else ""
    if not line.startswith("|"):
        continue
    cols = [c.strip().replace(chr(96), "") for c in line.strip("|").split("|")]
    if len(cols) == 3 and cols[0].startswith("std.") and cols[1].isdigit():
        purposes[cols[0]] = cols[2]
    if len(cols) >= 4 and section:
        for key in cols[0].split(" / "):
            if re.fullmatch(r"\w+", key):
                rows.setdefault(section+"."+key, [cols[1], cols[2], "|".join(cols[3:]).strip()])
    if len(cols) == 3 and cols[1].startswith(cols[0]+"("):
        core[cols[0]] = cols[1:]
    if len(cols) == 4 and cols[0].startswith("ER0-") and "." in cols[1]:
        errors[cols[1].removeprefix("std.")] = cols[2]

    if len(cols) == 2 and (match := re.match(r"(\w+)\(", cols[0])):
        if match[1] in {f["name"] for m in manifest["modules"] if m["module"] == "std.time" for f in m["functions"]}:
            errors["time."+match[1]] = cols[1]
    if len(cols) == 2 and section == "std.error":
        for name in re.findall(r"(\w+)\(", cols[0]):
            errors["error."+name] = cols[1]

core.update({
    "cstruct_pack": ["cstruct_pack(value T) CStruct", "将具有 C 布局的结构体装入携带布局哈希的 CStruct。"],
    "cstruct_bytes": ["cstruct_bytes(value T 或 CStruct) Bytes", "按 C 布局提取字节。"],
    "cstruct_unpack": ["cstruct_unpack(template T, data Bytes 或 CStruct) Result<T,std.error.Value>", "以模板值指定目标 C 布局，检查长度后还原结构体。"]
})
rows.update({
    "std.result.ignore": ["Result<T,E>", "void", "显式丢弃已求值的结果，也支持无载荷成功值。"],
    "std.result.map_err": ["Result<T,E>、fn(E) -> F", "Result<T,F>", "只有失败时才调用转换函数，将错误映射到新类型。"],
    "std.result.unwrap_or_else": ["Result<T,E>、fn(E) -> T", "T", "成功时直接取值，只有失败时才调用恢复函数。"],
    "std.strings.split": ["text string、separator string", "[]string", "按分隔符拆分字符串，返回按原顺序排列的字符串切片。"],
})

for name in ("sizeof", "alignof"):
    core[name][0] = core[name][0].replace("标量或固定数组", "标量、固定数组或 C 布局结构")
    core[name][1] = core[name][1].split("；")[0]+"，也支持 @repr(C) 结构。"
core["ok"][1] = "构造成功分支，错误类型由上下文补齐。Result<void,E> 使用 ok()。"
rows["std.process.run_with"][:2] = [rows["std.process.run"][0]+"、string（cwd）、map[string]string（env）", rows["std.process.run"][1]]
rows["std.strings.pad_right"][2] = rows["std.strings.pad_left"][2].replace("左侧", "右侧")
rows["std.encoding.unpack_f64"][2] = "解出双精度浮点数。" + rows["std.encoding.unpack_f32"][2]
for key, item in rows.items():
    if item[0] == "同上" and key.startswith("std.sets."):
        item[0] = rows["std.sets.union"][0]

for line in (HERE / "notes.txt").read_text(encoding="utf8").splitlines():
    if line.startswith("["):
        prefix = line[1:-1]
    elif line:
        name, desc = line.split(" ", 1)
        errors[prefix+"."+name] = desc
for op, action in zip("add sub mul neg abs pow".split(), "加法 减法 乘法 取负 取绝对值 乘方".split()):
    for mode, rule in zip(("checked","wrapping","saturating"), ("溢出时返回错误", "溢出时按 64 位回绕", "溢出时取有符号整数边界")):
        key = "math."+mode+"_"+op
        errors[key] = "整数"+action+"，"+rule+"。"+errors[key]
for op, action in zip("sinh cosh tanh asinh acosh atanh".split(), "双曲正弦 双曲余弦 双曲正切 反双曲正弦 反双曲余弦 反双曲正切".split()):
    errors["math."+op] = "计算"+action+"。"+errors["math."+op]

purposes.update({"std."+k:v for k,v in zip(
    "alg_integer cli conc csv group ini iter result router sse toml".split(),
    "有序整数查找 命令行参数与帮助 并发与分片调度 CSV读写 分组与索引 INI配置 惰性迭代 结果与错误处理 路由与中间件 服务端推送事件 TOML配置".split())})


def split_args(text):
    if text in ("", "无"):
        return []
    depth, start, parts = 0, 0, []
    for i, ch in enumerate(text+","):
        if ch in "(<（":
            depth += 1
        if ch in ")）" or (ch == ">" and text[i-1] != "-"):
            depth -= 1
        if not depth and ch in ",、":
            parts.append(text[start:i].strip())
            start = i+1
    return parts


def normalize(t):
    return re.sub(r"map<(\w+),(\w+)>",r"map[\1]\2",t).replace("multi<int,int,bool>", "(int, int, bool)")


entries = []
for group in manifest["modules"]:
    module = group["module"]
    for f in group["functions"]:
        key = module+"."+f["name"]
        if key in rows:
            params, result, note = rows[key]
            args = split_args(params)
            if module == "std.file":
                args = [s.replace("f.", "file.") for s in args]
                result = result.replace("f.", "file.")
        else:
            args = list(map(normalize, f["host_parameters"]))
            result = normalize(f["host_result"])
            note = errors[key[4:]]
        assert len(args) == len(f["host_parameters"]) and all(args) and result and note, (key, args, f)
        entries.append(dict(id=key, group=module, name=f["name"], args=args, result=result, desc=note, since=f["since"], mut=f["mutates_first"]))

for item in manifest["core_builtins"]:
    name = item["name"]
    sig, note = core[name]
    params, result = sig[len(name)+1:].split(") ",1)
    entries.append(dict(id="core."+name,group="core",name=name,args=split_args(params),result=result,desc=note))

for item in sorted(manifest["source_modules"], key=lambda item: item["module"]):
    module = item["module"]
    path = ROOT / item["repo_path"]
    code = read(path)
    for m in re.finditer(r"^pub fn ([\w.]+)(<[^>]+>)?\((.*?)\)\s*(?=(?:fn\(|[\w\[]|\{))([^{}\n]*)\{",code,re.M):
        name, generic, params, result = m.groups()
        key = module+"."+name
        note = errors.get(key[4:])
        if name.startswith("MatchView.get_"):
            note = "按名称取得 "+name[14:]+" 类型的参数，未提供时检查可选值。"
        if name.startswith("MatchView.rest_"):
            note = "按名称读取剩余位置参数，转换为 "+name[15:]+" 切片。"
        if name.startswith("View.as_"):
            note = "以 "+name[8:]+" 类型读取 TOML 值，类型不符时检查错误。"
        assert note, key
        entries.append(dict(id=key,group=module,name=name,args=split_args(params),result=result.strip() or "void",desc=note,generic=generic or "",src=True))
    assert sum(e["group"] == module and e.get("src",False) for e in entries) == len(re.findall("^pub fn ",code,re.M)), module

purposes.update({"core":"无需导入即可使用的全局函数","std.signal":"信号订阅和停机通知"})
purposes.update({"std.ip":"IP 地址和网段", "std.bufio":"缓冲读写", "std.fsx":"原子替换和通配",
                 "std.jsonx":"JSON 指针、差异与合并补丁"})
topics = {
    "basic": ("语言基础", [
        ("入口与导入", "用 import 引入模块并指定别名。默认入口是 fn main()。保存为 main.hua，在文件所在目录执行 hua run main.hua。", "import std.strings as strings\n\nfn main() {\n    print(strings.upper_ascii(\"Hua\"))\n}"),
        ("const · let · var", "const 定义编译期常量。let 绑定只读，var 允许重新赋值。声明时可写出类型，也可交给编译器推断。", "const limit int = 10\nfn main() {\n    let step = 2\n    var value = 0\n    value += step\n    print(value < limit)\n}"),
        ("注释与除法", "# 注释到行尾，#* 与 *# 包围可嵌套的块注释。/ 用于真除法，// 向下整除，% 的结果与除数同号。", "fn main() {\n    #* 运算符示例 *#\n    print(7 / 2, 7 // 2, -7 % 2)  # 3.5 3 1\n}"),
        ("类型与转换", "默认整数 int 和浮点 float 都是 64 位。混合运算前先显式转换。byte 是 u8 的别名，缩窄时检查范围。", "fn main() {\n    let n i16 = 42\n    print(float(n) + 0.5)\n}"),
        ("if · else", "条件必须为 bool。使用 &&、|| 和 ! 组合条件，前两者按短路规则求值。", "fn main() {\n    let n = 7\n    if n > 0 && n < 10 { print(n) }\n    else { print(0) }\n}"),
        ("for · while", "用 .. 遍历左闭右开区间，..= 包含终点，by 指定步长。continue 跳过本轮，break 退出当前循环。", "fn main() {\n    for i in 1..=5 by 2 { print(i) }\n    var n = 3\n    while n > 0 {\n        n -= 1\n        if n == 1 { continue }\n        print(n)\n    }\n}"),
        ("fn · return · 多返回值", "函数先写参数名再写类型。多个返回值按位置解构，顺序与返回声明一致。", "fn divmod(a int, b int) (int, int) {\n    return a // b, a % b\n}\nfn main() {\n    let q, r = divmod(7, 3)\n    print(q, r)\n}"),
        ("mut · 写入权限", "普通参数默认只读。要修改调用者的切片，声明 mut 参数并传入有写入能力的变量。", "fn bump(mut items []int) {\n    if len(items) > 0 { items[0] += 1 }\n}\nfn main() {\n    var a = [2, 3]\n    bump(a)\n    print(a[0])\n}"),
        ("Optional · nil", "T? 表示可能没有值。先排除 nil 再使用，或用 unwrap_or 给出缺省值。", "fn next(x int?) int {\n    if x == nil { return 0 }\n    return x + 1\n}\nfn main() { print(next(nil), next(2)) }"),
        ("Result · 错误传播", "用 ok 或 err 表示成功或错误。Result<T> 默认使用 string 错误。? 在失败时向外返回错误，在成功时取出值。", "fn positive(n int) Result<int> {\n    if n <= 0 { return err(\"expected positive\") }\n    return ok(n)\n}\nfn twice(n int) Result<int> {\n    let value = positive(n)?\n    return ok(value * 2)\n}\nfn main() { print(unwrap_or(twice(3), 0)) }"),
        ("defer · 退出清理", "将清理动作推迟到退出时执行。多次登记按后进先出顺序执行。", "fn main() {\n    defer print(\"A\")\n    defer print(\"B\")\n    print(\"C\")\n}"),
        ("数组与切片", "固定数组 [N]T 赋值复制内容，切片 []T 共享视图。索引从 0 起，切片右端不包含在内。固定长度不能写成 02 或 0_2。", "fn main() {\n    var a [3]int = [1, 2, 3]\n    var view = a[1:]\n    view[0] = 7\n    print(a[1])\n}"),
        ("map · 键值映射", "用 map[K]V 声明键值类型。下标读取缺失键得到 nil，has 检查键是否存在。", "fn main() {\n    var counts = map[string]int{}\n    counts[\"hua\"] = 2\n    print(unwrap_or(counts[\"hua\"], 0))\n}"),
        ("struct · interface · 方法", "方法通过 self 访问接收者。具备接口要求的同名同签名方法即可满足接口。", "interface Named { fn name() string }\nstruct Item { value string }\nfn Item.name() string { return self.value }\nfn show(v Named) { print(v.name()) }\nfn main() { show(Item{value: \"Hua\"}) }"),
        ("enum · match", "枚举分支可以携带数据。用 match 分别处理各分支，在模式中绑定载荷。", "enum Event { Number(int), Empty }\nfn show(e Event) {\n    match e {\n        Number(n) => { print(n) }\n        Empty => { print(0) }\n    }\n}\nfn main() { show(Event.Number(3)) }"),
        ("泛型 · 类型推断", "用尖括号声明类型参数。在实参足以推断类型时可省略调用处的类型参数。", "fn identity<T>(value T) T { return value }\nfn main() {\n    print(identity<int>(3), identity(\"Hua\"))\n}"),
        ("函数值与闭包", "函数签名可作参数类型。局部函数捕获外层值的只读快照。", "fn apply(x int, f fn(int) -> int) int { return f(x) }\nfn main() {\n    let delta = 2\n    fn add(n int) int { return n + delta }\n    print(apply(3, add))\n}"),
        ("async · await · taskgroup", "async 函数返回任务，await 等待结果。在 taskgroup 块内组织相关任务。下面的程序还演示 parallel simd 循环和任务状态查询。", read("examples/concurrency.hua")),
        ("@entry · 自定义入口", "用 @entry 指定程序入口。示例同时展示局部类型、枚举、闭包和泛型。", read("examples/language_features.hua")),
        ("Result<void> · 入口错误", "程序入口可以返回 Result<void>。使用 ? 传播失败，成功时用 ok() 返回。这个示例只接受空参数列表。", read("examples/entry_result.hua")),
        ("Task · spawn move", "用 spawn move 将文件独占移交给子任务。子任务通过 give_back 归还，父任务等待结束后用 take_file 领取。运行前准备 input.txt。", read("examples/task_return.hua")),
    ])
}
chapters = []
for path in sorted((ROOT/"examples/tutorial").glob("ch*/package.hua")):
    text = read(path)
    head, body = text.split("**#", 1)
    title = head.splitlines()[1].split("：",1)[1]
    chapters.append((title, "随仓教程模块。通过 hua run examples/tutorial/main.hua 运行教程入口。",body.strip()))
topics["tutorial"] = ("实例教程", chapters)
purposes.update({k:v[0] for k,v in topics.items()})

for key, (name, items) in topics.items():
    for i,(title, desc, code) in enumerate(items, 1):
        entries.append(dict(id=key+"."+str(i),group=key,name=title,desc=desc,code=code.strip(),kind="教程模块" if key=="tutorial" else "完整程序"))

# Excerpts are taken from examples only. Keep partial examples distinct from programs.
samples = {}
for path in sorted((ROOT/"examples").rglob("*.hua")):
    text = read(path)
    for mod, alias in re.findall(r"^import (std\.\w+) as (\w+)",text,re.M):
        for line in text.splitlines():
            if not line.strip().startswith("#") and len(line)<145:
                for fn in re.findall(r"\b"+alias+r"\.(\w+)\s*\(",line):
                    samples.setdefault(mod+"."+fn, ("import "+mod+" as "+alias+"\n\n"+line.strip(),path.relative_to(ROOT).as_posix()))

examples = {
    "strings.split": ('let parts = strings.split("春,夏,秋,冬", ",")\nprint(len(parts))\nprint(parts[0], parts[2])', "4\n春 秋"),
    "strings.join": ('print(strings.join(["Hua", "语言"], " · "))', "Hua · 语言"),
    "strings.split_n": ('let parts = strings.split_n("a:b:c", ":", 2)\nprint(parts[1])', "b:c"),
    "strings.rsplit_n": ('let parts = strings.rsplit_n("a:b:c", ":", 2)\nprint(parts[0])', "a:b"),
    "strings.contains": ('print(strings.contains("Hello Hua", "Hua"))', "true"),
    "strings.trim": ('print(strings.trim("  Hua  "))', "Hua"),
    "strings.replace": ('print(strings.replace("a-b-c", "-", "/"))', "a/b/c"),
    "strings.upper_ascii": ('print(strings.upper_ascii("Hua"))', "HUA"),
    "strings.index": ('print(strings.index("Hua", "u"))', "1"),
    "strings.rune_count": ('print(unwrap(strings.rune_count("花A")))', "2"),
    "list.append": ('var items = list.from_slice([1, 2])\nlet size = list.append(items, 3)\nprint(unwrap(size))', "3"),
    "alg.sorted": ('let items = unwrap(alg.sorted([3, 1, 2]))\nprint(items[0], items[1], items[2])', "1 2 3"),
    "json.decode": ('let data = json.decode("{\\"x\\": 2}")\nprint(is_ok(data))', "true"),
    "regex.compile": ('let pat = unwrap(regex.compile("[0-9]+"))\nprint(regex.is_match(pat, "Hua 26"))', "true"),
    "core.len": ('print(len("花"), len([1, 2]))', "3 2"),
    "core.print": ('print("Hello", "Hua")', "Hello Hua"),
}
for e in entries:
    key = e["id"].removeprefix("std.")
    if key in examples:
        content,out = examples[key]
        prefix = "" if e["group"]=="core" else "import "+e["group"]+" as "+key.split(".")[0]+"\n\n"
        e.update(code=prefix+"fn main() {\n    "+content.replace("\n","\n    ")+"\n}",out=out,kind="完整程序")
    elif e["group"] == "std.router" and e["name"] != "incoming":
        e.update(code=read("examples/router.hua").strip(),kind="完整程序")
    elif key in ("iter.from_slice","iter.filter","iter.take","result.map","group.count_by"):
        e.update(code=read("examples/iter_group_result.hua").strip(),kind="完整程序")
    elif e["id"] in samples:
        s, origin = samples[e["id"]]
        e.update(code=s,kind="示例节选",origin=origin)

# Programs with concrete, local inputs. No filesystem writes or remote services.
calls = {
    "core": {"str":"42", "int":'"42"', "float":"42", "clone":"[1, 2]", "sqrt":"9.0",
             "min":"3, 5","max":"3, 5","abs":"-3","clamp":"8, 0, 5","type":"42",
             "has":'map[string]int{"a": 1}, "a"', "sizeof":"i32(2)", "alignof":"i64(1)",
             **{x:"42" for x in "byte i8 i16 i32 i64 u8 u16 u32 u64 f32 f64 usize isize".split()}},
    "strings": {
        "repeat":'"Hua", 2',"join":'["a","b"], ":"',"slice":'"hello", 1, 3',
        "slice_runes":'"春夏秋冬", 1, 3',"splitlines":r'"a\nb", false',"lines":r'"a\nb"',
        "replace_n":'"a-a-a", "a", "b", 2',"format_float_grouped":'1234.5, 2, ","',
        "format_int_grouped":'123456, ","',"parse_int":'"ff", 16',"parse_float":'"1.5"',
        "format_int":'255, 16',"format_float":'1.25, 2',"from_codepoints":"[72, 117, 97]",
        "template":'"Hello {name}", map[string]string{"name": "Hua"}',
        "format":'"Hello {}", ["Hua"]',"fields":'"red  green blue"',
        **{x:'"Hua", 7, "-"' for x in ["pad_left","pad_right","center"]},
    },
    "alg":{**{x:"[1, 2, 3], 2" for x in "contains index lower_bound upper_bound binary_search chunk windows".split()},
           **{x:"[1, 2, 3], fn(n int) bool { return n > 1 }" for x in "filter any all find find_index partition".split()},
           "map":"[1, 2, 3], fn(n int) int { return n * 2 }",
           "fold":"[1, 2, 3], 0, fn(a int, b int) int { return a + b }"},
    "path":{"ext":'"example.hua"',"basename":'"src/main.hua"',"dirname":'"src/main.hua"',"normalize":'"src/./main.hua"'},
    "alg_integer":{"lower_bound":"[1, 3, 5], 4"},
    "time":{"monotonic_ns":"","unix_ms":""},
    "url":{"encode":'"Hello Hua"',"decode":'"Hello%20Hua"',"build_query":'map[string]string{"lang":"zh"}'},
    "list":{"from_slice":"[1, 2, 3]"},
    "json":{"encode":'map[string]int{"count": 3}'},
    "group":{x:'["red", "blue", "red"], fn(s string) string { return s }' for x in ["group_by","distinct_by"]},
    "regex":{"escape":'"a+b"'},
}
for e in entries:
    if e.get("kind")=="完整程序" or "args" not in e:
        continue
    mod, name = e["group"].removeprefix("std."), e["name"]
    arg = calls.get(mod,{}).get(name)
    if mod=="strings" and arg is None:
        if e["args"]==["string"]:
            arg = '"Hua 语言"'
        if e["args"]==["string","string"]:
            arg = '"ab:cd:ef", ":"'
    if mod=="math":
        arg = ", ".join(("1.5" if name=="acosh" else "0.5") if t.startswith("float") else "3" for t in e["args"])
    if mod=="alg" and e["args"]==["[]T"]:
        arg = "[2, 1, 2]"
    if arg is None:
        continue
    expr = ("" if mod=="core" else mod+".")+name+"("+arg+")"
    if e["result"].startswith("Result<"):
        expr = "unwrap("+expr+")"
    body = "print("+expr+")"
    if e["result"].startswith("("):
        names = ", ".join("v"+str(i) for i in range(len(split_args(e["result"][1:-1]))))
        body = "let "+names+" = "+expr+"\n    print("+names+")"
    header = "" if mod=="core" else "import std."+mod+" as "+mod+"\n\n"
    e.update(code=header+"fn main() {\n    "+body+"\n}",kind="完整程序")
    e.pop("origin", None)


# Parameter names here are reading aids for positional builtins.
labels = {}
for spec in """
http.get url headers timeout_ms
http.post url headers body timeout_ms
http.request,open_stream method url headers body options
http.header,stream_header response name
http.read_request reader max_header_bytes max_body_bytes timeout_ms
http.request_header request name
http.respond,respond_keep_alive writer status headers body
tcp.connect address port timeout_ms
tcp.listen address port backlog
tcp.accept listener accept_timeout_ms io_timeout_ms
tcp.accept_shared acceptor accept_timeout_ms io_timeout_ms
stream.copy writer reader limit
stream.read,read_exact reader count
stream.limit,read_all reader limit
stream.write,write_all writer data
signal.wait subscription timeout_ms
signal.subscribe names
signal.raise name
dns.lookup_host,lookup_v4,lookup_v6 host timeout_ms
dns.reverse_lookup ip timeout_ms
fs.temp_dir parent prefix
stream.copy_n dst src n buf_size
compress.gzip_decompress data limit
compress.gzip_reader reader limit
regex.compile pattern
regex.compile_with pattern flags
regex.is_match,find,captures pattern text
regex.find_all,captures_all,split pattern text limit
regex.replace_all,replace pattern text replacement
regex.replace_expand,replace_all_expand pattern text template
regex.match_group,match_span matched index
regex.match_name matched name
error.make domain code message
error.wrap domain code message cause
error.from_string message origin
error.with_context problem context
error.with_origin problem origin
error.with_native problem native_domain native_code
result.map_err input transform
result.unwrap_or_else input recover
process.start argv cwd env
process.wait child timeout_ms
task.sleep milliseconds
task.timeout job timeout_ms
task.all,race first second
time.utc_from_parts year month day hour minute second millisecond
time.offset_seconds,format_rfc3339_in unix_ms zone
time.format_in unix_ms layout zone
time.parse_in,parse_candidates text layout zone
time.days_in_month year month
time.since_ns start_ns
time.format_rfc3339_offset unix_ms offset_minutes
time.load_zone name
time.compile_layout pattern
strings.join items separator
strings.split_n,rsplit_n text separator max_parts
strings.replace text old replacement
strings.replace_n text old replacement limit
strings.slice,slice_runes text start end
strings.repeat text count
strings.pad_left,pad_right,center text width fill
strings.parse_int text base
strings.format_int number base
strings.format_float number precision
strings.format_float_grouped number precision separator
strings.format_int_grouped number separator
strings.format,template pattern values
strings.splitlines text keep_ends
list.append items item
list.get,remove_at items index
list.swap items first second
list.set,insert items index item
list.truncate items length
list.slice items start end
list.reserve items capacity
buffer.reserve buffer capacity
bytes.slice data start end
bytes.at data index
bytes.concat first second
bytes.read_i64_le,read_u32_le data offset
encoding.pack_int,pack_uint number width order
encoding.unpack_int,unpack_uint data offset width order
encoding.pack_f32,pack_f64 number order
encoding.unpack_f32,unpack_f64 data offset order
fs.write_text,append_text path text
fs.write_bytes,append_bytes path data
json.get,remove object key
json.at array index
json.set object key item
json.set_at array index item
json.append array item
maps.get_or items key fallback
maps.pop items key
maps.merge items other
maps.update items key initial transform
alg.fold items initial combine
alg.zip_with left right combine
heap.smallest,largest items k
heap.push_by_key items item key
random.new seed
random.int rng lo hi
random.sample rng items count
random.bytes rng count
random.choice,shuffle rng items
test.assert condition message
test.not_equal actual expected
""".strip().splitlines():
    pattern,*tokens=spec.split()
    module,methods=pattern.split(".")
    for method in methods.split(","):
        labels["std."+module+"."+method]=tokens

for e in entries:
    if "args" not in e or e.get("src") or e["group"]=="core":
        continue
    key, mod = e["id"], e["group"][4:]
    if key == "std.time.utc_from_parts":
        e["args"]=["int"]*7
    if key=="std.signal.raise":
        e.pop("code",None)
        e.pop("origin",None)
    if key.startswith("std.error."):
        e["desc"]=e["desc"].replace("e.Value","std.error.Value")
    if key in labels:
        assert len(labels[key])==len(e["args"]),key
    for i,t in enumerate(e["args"]):
        if re.match(r"^(?!mut )[a-z]\w* ", t):
            continue
        hint=re.search(r"（([a-z_]\w*)）",t)
        name=hint[1] if hint else ""
        if key in labels:
            name=labels[key][i]
        if not name and mod=="strings":
            name=["text","part"][i]
        if not name and mod=="math":
            name=["x","y"][i]
        if not name and mod in ("sets","simd"):
            name=["left","right"][i]
        if not name and t.startswith("fn("):
            name="callback"
        if not name and len(e["args"])==1:
            name={"fs":"path","path":"path","error":"problem","task":"job","log":"message","io":"text","process":"child","json":"value"}.get(mod,"value")
        if not name:
            name=["first","second","third","fourth"][i]
        clean=re.sub(r"（[a-z_]\w*）","",t)
        e["args"][i]=name+" "+clean

for e in entries:
    if "args" not in e:
        continue
    m, name = e["group"].removeprefix("std."), e["name"]
    if "code" not in e:
        values = []
        for i,t in enumerate(e["args"],1):
            ident = re.match(r"([a-z]\w*) ",t)
            label = re.search(r"（([a-zA-Z_]\w*)）",t)
            values.append(label[1] if label else ident[1] if ident and ident[1]!="mut" else "arg"+str(i))
        target = name if m=="core" else ("instance."+name.split(".")[-1] if "." in name else m+"."+name)
        expr = target+"("+", ".join(values)+")"
        ret = e["result"]
        if ret.startswith("("):
            expr="let "+", ".join("v"+str(i) for i in range(len(split_args(ret[1:-1]))))+" = "+expr
        elif ret!="void":
            expr="let value = "+expr
        if ret.startswith("Result<"):
            expr += "\nif is_err(value) {\n    print(unwrap_err(value))\n}"
        e.update(code=expr,kind="调用模板")


for e in entries:
    if e.get("args") and not e.get("src"):
        e["args"]=[re.sub(r"^(\w+) mut ",r"mut \1 ",t) for t in e["args"]]
    if e["id"]=="std.math.asin":
        e["desc"]="反正弦，结果为弧度。输入超出 [-1, 1] 时返回 MATH_DOMAIN。"
    if e["id"]=="std.math.acos":
        e["desc"]="反余弦，结果为弧度。输入超出 [-1, 1] 时返回 MATH_DOMAIN。"
    if e["id"]=="std.regex.split":
        e["desc"]+="零宽匹配后前进一个 Unicode 标量，分割结果保留该标量。"
    if e["group"]=="std.error":
        e["desc"]={"domain":"读取错误所属的域。","code":"读取错误码。","message":"读取面向用户的消息。","make":"创建带域、错误码和消息的标准错误。","wrap":"包装已有错误并保留原因链。"}.get(e["name"],"")+e["desc"]
    assert e.get("code") and e["desc"], e["id"]

ids = {e["id"] for e in entries}
assert len(ids)==len(entries)
assert len(chapters)==8, "教程目录已改变，请检查章节"
assert len(entries) == sum(len(x["functions"]) for x in manifest["modules"])+len(manifest["core_builtins"])+sum(bool(x.get("src")) for x in entries)+sum(len(x[1]) for x in topics.values())
assert all(e["group"] in purposes for e in entries)
data = json.dumps({"items":entries,"modules":purposes,"version":read("README.md").splitlines()[0].split()[-1]},
                  ensure_ascii=False,separators=(",",":")).replace("<",r"\u003c")
html = (HERE/"reader.html").read_text(encoding="utf8").replace("/*DATA*/",data)
output = ROOT/"docs/Hua参考手册.html"
if "--check" in sys.argv:
    if not output.exists() or read(output)!=html:
        raise SystemExit("手册需要更新，请执行 python tools/reference/build.py")
else:
    output.write_text(html, encoding="utf8",newline="\n")
print(output.name, len(entries), "entries", len(set(e["group"] for e in entries if e["group"].startswith("std."))),"modules")
