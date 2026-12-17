# Hua 0.1.0-dev

**[Hua 离线参考手册](docs/Hua参考手册.html)**　下载或在本地双击打开，按 Ctrl+K 搜索语法、模块和方法。单个 HTML 文件可独立使用。

从设计思想开始系统学习、检查每项规则，请先读 [Hua语言百科与设计核对](docs/语言百科与设计核对.md)：36章、207个编号条目，已有内容填入，未定结论留空，可逐项确认。


Hua 是静态类型的轻量系统脚本语言。默认用寄存器 VM 运行源码，也支持 AST 解释、独立 HUAB 和原生发布。Hua 编译器已在 Windows 上验证两代自举产物一致。当前随仓 SDK 含 35 个内建模块和 11 个纯 Hua 源码模块。

在 Windows x64 的 PowerShell 中进入仓库根目录，使用随仓 SDK 运行示例。未设置 `HUA_HOME` 时，命令会从自身所在的 `bin` 目录定位 SDK。若已安装多个版本，先用 `env` 核对实际路径。

```powershell
.\huaBin\bin\hua.exe help
.\huaBin\bin\hua.exe version
.\huaBin\bin\hua.exe env
.\huaBin\bin\hua.exe doctor
.\huaBin\bin\hua.exe run .\examples\iter_group_result.hua
.\huaBin\bin\hua.exe run .\examples\router.hua
```

要先生成字节码再运行，可执行 `hua build .\examples\hello.hua -o .\hello.huab`，随后执行 `hua run .\hello.huab`。完整 Windows SDK 默认使用 Hua 编写的[归档编译器](selfhost/archive_main.hua)，[后端选择与输出规则](docs/开发与运行指南.md#使用-hua-编译器生成字节码)见开发指南。

[泛型与结果组合](examples/iter_group_result.hua)展示按需读取和分组。[HTTP 路由](examples/router.hua)展示参数匹配和中间件，最后输出 `Hello, Hua`。更多用法见[开发指南](docs/开发与运行指南.md#sdk-quick-run)、[路由参考](docs/标准库与内建接口.md#router)和[异步文件示例](examples/async_file.hua)。

写好第一个程序后：保存为main.hua，在它所在目录的VS Code终端输入 `hua run .\main.hua`。 Windows 原生 SDK 可用 `hua run --release .\main.hua` 一次完成原生构建与运行。详细步骤和找不到hua时的处理见 [第一个程序怎么运行](docs/开发与运行指南.md)。

先读 [项目概览与进度](docs/项目概览与进度.md)：已完成什么、尚缺什么、现在能做什么，以及入门/构建/部署步骤。文档按改动涉及的内容维护，无需全量同步。
全部文档的中文文件名和历史资料入口见 [文档目录](docs/文档目录.md)。运行耗时测量、应用模块布局和编译器目录说明见 [运行计时与模块结构](docs/开发与运行指南.md)。
第一批25接口（数学/算法/时钟/getenv）已实现，见 [数学与算法接口合同](docs/标准库与内建接口.md)，可运行examples/algorithms_config.hua。
标准库补齐计划与算法/Agent能力差距见 [标准库设计与实现路线](docs/标准库设计与实现路线.md)。
标准库和公开函数清单：[标准库与内建接口](docs/标准库与内建接口.md)。

```powershell
.\scripts\build.ps1
.\tests\build\hua.exe version
.\tests\build\hua.exe check .\examples\hello.hua
.\tests\build\hua.exe ast .\examples\hello.hua
.\tests\build\hua.exe run .\examples\hello.hua
.\tests\build\hua.exe run .\examples\fibonacci.hua
.\tests\build\hua.exe run .\examples\struct.hua
.\tests\build\hua.exe run .\examples\binary_search.hua
.\tests\build\hua.exe run .\examples\modules\main.hua
.\tests\build\hua.exe run .\examples\comments.hua
.\tests\build\hua.exe bytecode .\examples\modules\main.hua
.\tests\build\hua.exe interpret .\examples\modules\main.hua
```

`run hello.hua` 输出 `Hua`；`run struct.hua` 输出 `5`；fibonacci 输出前十个斐波那契数。
`check` 加载完整本地依赖图，再检查作用域、声明、可变性、函数签名和已知基础类型。
`ast` 只解析当前文件；`run` 在全部依赖通过语义检查后编译为指令并交给 VM 执行。
`interpret` 保留原解释器供对照；`bytecode` 只显示指令，不执行。
退出码：0 成功，1 输入/读取/检查/执行或普通入口Err，2 命令用法错误，3 内部故障。默认main无需返回；可选Result<void>入口可用?传播失败，int返回保持旧行为。公开Hua编译器入口为selfhost/compiler_main.hua，运行方式与错误分类见 [A06公开入口](docs/语言设计与类型规则.md#a06-entry-contract)。

## 构建

C++20 + CMake 3.20+ + Wasmtime C API SDK。Wasmtime SDK 与编译工具包不提交到 Git。克隆后请从 [官方 Release](https://github.com/bytecodealliance/wasmtime/releases/tag/v49.0.2) 获取对应平台 C API SDK，解压到 `.tools/` 的默认目录，或用 `-DWASMTIME_ROOT=...` 指定。

```powershell
cmake -S . -B tests/build
cmake --build tests/build --config Release
ctest --test-dir tests/build -C Release --output-on-failure
```

本机的 `scripts/build.ps1` 复用既有 Android SDK CMake/Ninja 和 `.tools/` 便携式 LLVM-MinGW。
脚本不下载或安装工具。Windows CLI 静态链接 C++ 库，支持中文文件路径。

Windows x64 原生 SDK 装配后，可用 `hua build --release .\main.hua -o .\out\hello.exe` 生成原生应用。[安装、发布与重建编译器](docs/开发与运行指南.md#windows-native-sdk)
运行目录须保留 `hua.exe` 与 `wasmtime.dll`；Native 模块还需要其动态库。SDK 来源、许可证与校验值见 Phase 4 文档。
本次实际验证的是 Windows Clang 23.1.2；未宣称跨平台工具链全部实测。

## 可选 Python 包兼容

独立 Native 插件可嵌入 CPython 3.12，导入现成 Python 包并调用函数、类/方法；复杂对象使用句柄，基础数据通过 Json 交换。普通 Hua 核心不链接 Python，插件默认不构建。

```powershell
.\scripts\build.ps1 -PythonBridge -PythonHome 'C:\Users\liqia\AppData\Local\Programs\Python\Python312'
.\tests\build\hua.exe run .\tests\build\python_bridge\main.hua
```

输出 `Python sqrt: 9`、`missing package: true`、`handles: 0`。
本机还验证 packaging 26.3 的类实例与属性，以及解释器/VM/无源码 HUAB 对照；其他包需按 CPython 版本/平台/外部依赖单独验收。
完整 13 个接口、pip 项目安装、部署/释放/错误与兼容边界见 [Python Bridge合同](docs/运行时与扩展设计.md)。这是调用 Python 库，未提供自动转为 Hua 库的工具。

## 语义与执行

- 词法作用域、同层重复声明、未定义名称和声明顺序检查。
- `let`/`const` 不可重绑，`var` 可重绑；只读 struct/视图不可修改。
- const 支持编译期标量、常量引用和基本运算；不允许运行时变量、容器和函数调用作为常量求值输入。
- 函数、递归、函数值、参数/返回检查；无类型注解的信息不足时由运行时补充检查。
- bool 条件、短路逻辑、if/else、while、for、range/by、break/continue、return。
- struct 值复制、具名字段、普通方法；分析方法直接/间接 self 写入，要求可变 receiver。
- Slice 零复制 view；只读能力不能通过 var 别名升级；clone 深复制后可独立修改。
- Slice 参数默认只读；`mut []T` 允许修改传入的可变视图。
- 基础 int/float/bool/string/nil、算术/比较/位运算和显式转换。
- Map 构造/索引/缺失 nil/has/delete/快照遍历；多返回、逐项绑定、交换与 `_` 丢弃。
- Result<T,E>、ok/err、解包和 `?` 传播；Optional 检测/解包与不可重绑局部名称的 nil 分支收窄。
- core：print、str、int、float、len、clone、sqrt、min/max、abs、clamp、type，以及 has/delete、ok/err、is_ok/is_err、unwrap/unwrap_err/unwrap_or、is_some/is_none。

新能力的完整规则与运行例子见 [值与结果规则](docs/语言设计与类型规则.md) 和 [values.hua](examples/values.hua)。

执行顺序：登记函数/struct，按依赖顺序初始化模块一次，执行入口顶层语句，自动调用入口零参数 main（若存在）。
函数使用模块词法环境，不读取调用者的局部变量。所有源码先检查，再开始产生执行副作用。

## 程序输入与基础标准库

已提供 std.os、std.io、std.fs、std.strings、std.json、std.bytes、std.buffer、std.list，共 73 个函数。文件/输入/JSON 的可恢复错误返回 Result。

```powershell
'hello' | .\tests\build\hua.exe run .\examples\standard_library.hua -- .\examples\data\profile.json
.\tests\build\hua.exe build .\examples\standard_library.hua -o .\tests\build\standard_library.huab
'hello' | .\tests\build\hua.exe run .\tests\build\standard_library.huab -- .\examples\data\profile.json
```

输出 `HUA:3:hello`。参数在 `--` 后，文件相对路径基于工作目录，导入相对入口目录；check/build 不执行 I/O。
完整接口、JSON 数值/UTF-8/资源边界及解释器对照命令见 [基础标准接口](docs/标准库与内建接口.md)。
网络与数据库按用户选择留到后续阶段；当前没有 HTTP/SQLite 或文件流句柄接口。

## 字节、动态列表与缓冲

Bytes 保存任意字节，Buffer 支持追加文本/小端整数，List<T> 支持 append/extend/pop 与快照。修改需 var 或 mut 参数，clone 获得独立内容。

```powershell
.\tests\build\hua.exe run .\examples\binary_collections.hua -- .\tests\build\bootstrap.bin
.\tests\build\hua.exe build .\examples\binary_collections.hua -o .\tests\build\binary_collections.huab
.\tests\build\hua.exe run .\tests\build\binary_collections.huab -- .\tests\build\bootstrap.bin
```

示例写入 17 字节并读回验证，输出与解释器对照见 [字节与容器合同](docs/标准库与内建接口.md)。
[Hua 归档编译器](selfhost/archive_main.hua)已在 Windows 编译自身。原生归档器生成 C2，VM 运行 C2 生成 C3，两份 HUAB 逐字节一致。[复现步骤](docs/开发与运行指南.md#bootstrap-current) · [最近验收](docs/项目概览与进度.md#current-bootstrap-evidence)

## 本地模块

```hua
import geometry as geo
var p = geo.Point{x: 3.0, y: 4.0}
print(p.length())
```

上例使用 `examples/modules/geometry/package.hua` 的公开 Point 与方法。
入口目录为解析根，`import a.b` 先寻找 `a/b.hua`，再找 `a/b/package.hua`。
无别名时以 `a.b.name` 访问；支持 `pub fn`、`pub struct`、限定类型和具名初始化。
导入位于文件顶部；私有接口、缺失模块、循环与命名冲突均有定位诊断。
重复导入和菱形依赖共享缓存，仅初始化一次；依赖模块的 main 不自动调用。
模块测试和基础规则见 [VM/模块规则](docs/运行时与扩展设计.md)。

## HUAB 与扩展

```powershell
.\tests\build\hua.exe build .\examples\modules\main.hua -o .\tests\build\modules.huab
.\tests\build\hua.exe check .\tests\build\modules.huab
.\tests\build\hua.exe run .\tests\build\modules.huab
.\tests\build\hua.exe run .\tests\build\extensions\main.hua
.\tests\build\hua.exe build .\tests\build\extensions\main.hua
.\tests\build\hua.exe run .\tests\build\extensions\main.huab
```

`.huab` 保存整个程序的指令、声明与诊断源码；WASM 字节也嵌入文件。运行时无需原源码。
`build` 默认输出同名 `.huab`；`check`/`bytecode` 接受 `.huab`，读取时检查格式、CRC 与控制流栈状态。
源码模块之后依次查找 `.huam` / `package.huam`（Native 接口清单）、`.wasm` / `package.wasm`。
Native 使用 `include/hua/native.h` 的 opaque C ABI v1，支持标量与字符串；WASM 支持 i32/i64/f32/f64 导出函数，无 host imports/WASI。
Native DLL 不嵌入文件，需按原相对路径放在 HUAB 目录内；Native 是可信的同进程代码。
扩展示例输出 `42 42`、`hello Hua true`、`5 7`。
格式、接口、资源上限和部署方法见 [HUAB / Native / WASM](docs/运行时与扩展设计.md)。

## 已冻结的运算符与注释规则

`/` 为普通真除法，`//` 为整数整除，`%` 为取余，`**` 为幂。

```hua
#!/usr/bin/env hua
let a = 7 / 2 # 3.5
let b = 7 // 2 # 3
let c = 7 % 2 # 1
#* outer #* inner *# outer *#
```

`//` 与 `* / %` 同优先级、左结合，支持 `//=`。当前整除仅接受 int，负数向下取整。
负数取模满足 `a = (a // b) * b + a % b`；余数与除数同符号或为 0。

单行注释为 `# comment`；块注释为 `#* ... *#`，支持嵌套。
`##` 与 `#** ... **#` 分别预留为文档单行与文档块注释；当前按注释跳过，不生成文档或 AST 节点。
文件第一行的 `#!...` 是 shebang，由 Lexer 忽略；其他位置的 `#!` 按普通 `#` 行注释处理。
`//` 在所有位置只表示整除，不再识别为注释；`/* ... */` 不再是 Hua 注释。
Lexer 用 depth 计数处理嵌套，并记录各层普通/文档闭合标记；注释换行保留 NEWLINE。
字符串中的所有注释标记保持字面内容。完整规则见 `docs/语言设计与类型规则.md`。

## 当前限制

当前 VM 覆盖基础语言子集，不是完整 Hua V0.1：

- int/float 仍为有界 int64/有限 float64；精确 i/u/f 尺寸类型、显式转换与溢出检查已实现。
- 普通二元运算不隐式混合 int/float；浮点上下文可接收可精确表示的整数**字面量**。
- `float ** int` 支持整数指数，满足规范 Point.length 示例；整数负指数暂拒绝。
- 固定数值/bool/嵌套数组使用连续小端布局；非平凡元素仍是受管理 Value 槽位，不等于 C ABI 布局。
- 已有局部 Optional 分支/循环/早退收窄和已知调用的返回写能力推断；动态函数、深层字段别名仍保守。Optional<Result>、Map 直接 Result 值、通用 Tuple 尚未实现。
- ref/ptr 执行、unsafe 内存操作及复杂 FFI 仍未实现。
- 可导入本地 Hua 模块、标准库与外部包。用 `hua pkg bind` 生成 C/C++ 或 Python 绑定，详见[开发指南](docs/开发与运行指南.md)。
- `.huab` 可直接执行。跨模块复用请使用[源码模块](docs/开发与运行指南.md#a08-module-usage)。
- `hua build --release` 可生成原生程序。[原生发布与缓存](docs/VM与自举性能改造分析.md#native-release-route-20261114)列出适用范围。
- 默认每个 VM 执行器最多 1,000,000 条指令。用户函数调用深度在 Windows 为 1,024 层，其他平台源码默认 128 层，超限报 E4099。
- 本地模块图最多 128 文件/64 依赖层/64 MiB 源码，单文件 16 MiB。
- check 不是完整静态类型证明；动态值、索引、别名和数值边界仍需运行时检查。

## S1a：本地路径与文件状态

新增`std.path.join/normalize/basename/dirname/ext/relative`和`std.fs.stat/rename/replace/temp_file`。路径为宿主纯词法处理；rename不覆盖，replace同卷普通文件改名，temp排他创建并关闭，由调用者删除。

```powershell
.\tests\build\hua.exe check .\examples\local_paths.hua
.\tests\build\hua.exe run .\examples\local_paths.hua
.\tests\build\hua.exe interpret .\examples\local_paths.hua
.\tests\build\hua.exe build .\examples\local_paths.hua -o .\tests\build\local_paths.huab
.\tests\build\hua.exe run .\tests\build\local_paths.huab
```

输出`b demo.txt .txt`和`file 8`。错误、资源和平台边界见 [S1a合同](docs/标准库与内建接口.md#s1a路径与文件状态详细合同)。本次Windows验收；POSIX/第二卷未实测，不承诺断电持久提交。

## 工程目录

源码与正式模块保留在根目录；所有测试、诊断工具、构建输出和历史实验集中到 `tests/`。当前构建为 `tests/build/`，旧构建原样保存在 `tests/artifacts/`，不能直接复用其CMake缓存。职责、运行命令及旧路径对照见 [项目目录与迁移](docs/开发与运行指南.md#project-layout) 和 [测试目录说明](tests/目录说明.md)。

## 文件与验证

`include/hua` 和 `src` 保持前端、语义、值运算、解释器、编译器、VM 和模块加载分层。
2026-10-08 开启可选 Python Bridge 的完整CTest22/22通过（含GC/任务/并发、自举词法器与插件测试，桥接可选）。`tests/spec`：100 个语法样例、2608 检查；`tests/runtime`：187 个样例各跑两种引擎。
另有 114 项 VM/模块 CLI、46 项原 CLI、551 项 HUAB/Native/WASM CLI 检查，126 个持久化运行样例及 30 次 CRC 修复随机变异检查；stdout 与错误均有独立预期。
另有 269 项输入/标准库/JSON、185 项字节/列表/缓冲 CLI 检查，对照解释器/VM/无源码 HUAB，验证实际容量边界与独立 Python 字节/CRC。
HUAB 写入 v6、读取 v1–v6；Native ABI 仍为 1。
桥接新增 53 项离线对照，提供真实 packaging 26.3 路径时共 61 项；独立关闭桥接构建能运行 quickstart，核心无 Python 链接依赖。

原始 Nova 规范保留，Hua 命名副本及当前决定见：

- [项目概览与进度](docs/项目概览与进度.md)
- [开发与运行指南](docs/开发与运行指南.md)
- [语言设计与类型规则](docs/语言设计与类型规则.md)
- [运行时与扩展设计](docs/运行时与扩展设计.md)
- [标准库与内建接口](docs/标准库与内建接口.md)
- [标准库设计与实现路线](docs/标准库设计与实现路线.md)
- [设计决策与未决事项](docs/设计决策与未决事项.md)

## 仓库与许可证

项目仓库：[NssSSLY/Hua](https://github.com/NssSSLY/Hua)。沿用仓库已有的 [Apache 2.0 许可证](LICENSE)。
`.tools/`、`tests/build*/`、`tests/artifacts/`、`.hua/` 缓存和生成的 `.huab` 不提交，源码 `.huam` 接口清单正常保存。

## Phase 9 语言与类型示例

接口符合性、带数据枚举与穷尽 match、显式泛型和跨模块调用推断、局部函数/结构、词法块 defer 已可在两种执行器与 HUAB 中使用。
精确数值和固定数组支持范围/溢出检查及 sizeof/alignof；已知调用图推断容器返回写能力。

```powershell
.\tests\build\hua.exe run .\examples\language_features.hua
.\tests\build\hua.exe build .\examples\language_features.hua -o .\tests\build\language_features.huab
.\tests\build\hua.exe run .\tests\build\language_features.huab
```

97 个新增用例、549 项检查通过。语法、复制/捕获/布局规则和未开放项见 [语言与类型规则](docs/语言设计与类型规则.md)。

## GC、异步任务与并行计算

专用地址稳定GC已接入。async/await/spawn、Task<T>、结构化taskgroup，以及std.task取消/毫秒超时/all/race可运行。
parallel for支持独立数组计算，最多8线程块；simd for为受检查提示，std.simd.add/sub/mul使用实际SSE2浮点向量运算，无SSE2时采用标量后备。
任务隔离和资源移交见[运行时协议](docs/运行时与扩展设计.md#task-move)。读取旧程序或分发新产物前，请核对 [HUAB 版本与兼容范围](docs/运行时与扩展设计.md#current-huab-contract)。

```powershell
.\tests\build\hua.exe run .\examples\concurrency.hua
.\tests\build\hua.exe interpret .\examples\concurrency.hua
.\tests\build\hua.exe build .\examples\concurrency.hua -o .\tests\build\concurrency.huab
.\tests\build\hua.exe run .\tests\build\concurrency.huab
```

完整规则和输出见 [GC与并发合同](docs/运行时与扩展设计.md)。新增68用例、409项检查和当时完整CTest16/16通过（当前最新结果见项目概览）；GC根/循环、真实线程屏障/64上限、取消清理、SSE2指令和独立关闭Python构建均已核对。


## 本地安装、VS Code 与自举起步

现在可把核心安装到用户目录并配置PATH；未指定构建目录时，优先使用完整的tests/build，再使用tests/build-python-off中的运行文件。不需要为运行普通Hua程序安装C++工具链或Python。

```powershell
.\scripts\install-local.ps1 -AddToUserPath
hua run .\examples\hello.hua
hua build .\examples\hello.hua -o .\tests\build\hello.huab
hua run .\tests\build\hello.huab
hua test .\examples\hello.hua   # 运行文件中的 @test 函数（无则输出 0 passed, 0 failed）
code --install-extension .\tests\build\hua-language-0.1.0.vsix
```

安装包不存在时运行 `python .\scripts\package-vscode.py`。首次构建请先用build.ps1（默认生成tests/build，可指定-BuildDirectory tests/build-python-off）或前文CMake方式生成核心；其他构建可传安装脚本-BuildDirectory，例如 `.\scripts\install-local.ps1 -BuildDirectory tests/build -AddToUserPath`。配置用户PATH后重新打开其他终端/VS Code。安装目录选择、缺文件处理与本机验证见 [开发与运行指南](docs/开发与运行指南.md#windows-install-current)。
[VS Code 插件](editors/vscode/README.md)通过 `hua lsp` 提供实时诊断、补全和跨模块定义跳转，也提供检查、运行与构建命令。
Hua编写的 [词法器](selfhost/lexer.hua) 已能扫描自身源码；135输入、541项进程检查对照C++/解释器/VM/移除源码后的HUAB。插件6项针对性测试及真实VS Code隔离安装通过。

```powershell
hua run .\selfhost\main.hua -- .\selfhost\lexer.hua
```

A05节点池、P1/P2 Hua Parser、N1名称/模块和C04-T1类型/能力已通过对照；A11显式compiler预算已验证20个完整源文件及自身前端闭包。普通run/interpret仍是百万步；仅显式--execution-profile compiler选择编译任务预算。新命令与限制见[前端类型检查与预算](docs/开发与运行指南.md#a11-c04-usage)。

```powershell
python .\tools\hua_frontend.py check .\examples\frontend_modules\main.hua --hua .\tests\build\hua.exe -o .\tests\build\frontend.types.json
```

上述check由Hua分析、不执行输入，输出类型JSON；公共hua.exe check继续用C++前端。C05-L1已生成可校验VM核心树；C06-BC1已由Hua生成/验证指令，C07已提供当前子集完整HUAB容器编码；当前源码完整自举已在本机跑通（C2=C3逐字节相同），C09覆盖与正式验收待补，现有C++ Runtime保留。安装、限制与分阶段路线见 [开发与自举指南](docs/开发与运行指南.md)。

错误处理支持 `Result<void,E>`、只读的 `std.error.Value` 和默认的字符串错误。运行 `.\huaBin\bin\hua.exe run .\examples\error_foundation.hua` 查看用法。[Error 接口](docs/标准库与内建接口.md#standard-error-contract) · [Result 组合](docs/标准库与内建接口.md#result-combinators) · [历史验收](.codex-sync/knowledge/planning/2026-10-20-consolidation/originals/docs/项目概览与进度.md#er-foundation-verification)

`std.file` 提供文件句柄 `File` 和错误类型 `IOFailure`。
运行 `.\huaBin\bin\hua.exe run .\examples\file_stream.hua` 会在当前目录创建或覆盖 `hua-file-demo.bin`。[File 接口](docs/标准库与内建接口.md#standard-file-contract) · [所有权与配额](docs/运行时与扩展设计.md#d002-file-runtime) · [历史验收](.codex-sync/knowledge/planning/2026-10-20-consolidation/originals/docs/项目概览与进度.md#d002-b-verification)

Hua最小降级命令（先分析输入，再输出核心JSON，不运行输入）：

```powershell
python .\tools\hua_frontend.py lower .\examples\frontend_modules\main.hua --hua .\tests\build\hua.exe -o .\tests\build\frontend.core.json
```

查看 [C05使用与测试适配](docs/开发与运行指南.md#c05-usage) 和 [核心树合同](docs/语言设计与类型规则.md#c05-core-rules)。测试适配的字节码/HUAB仍由C++生成，生产CLI保持现有路径。

Hua指令生成命令（不执行输入；输出已回填/验证的指令JSON）：

```powershell
python .\tools\hua_frontend.py emit .\examples\frontend_modules\main.hua --hua .\tests\build\hua.exe -o .\tests\build\frontend.bytecode.json
```

查看[各阶段命令](docs/开发与运行指南.md#c06-usage)和[指令验证规则](docs/运行时与扩展设计.md#c06-bytecode-contract)。


Hua完整HUAB构建（当前SB1/BC1，不执行输入）：

```powershell
python tools/hua_frontend.py build examples/frontend_modules/main.hua --hua tests/build/hua.exe -o tests/build/frontend-hua.huab
.\tests\build\hua.exe run .\tests\build\frontend-hua.huab
```

示例输出 `2 2`。Hua 完成分析、降级、指令生成与二进制编码。Python 驱动负责监督、独立读取与发布。[两代自举复现](docs/开发与运行指南.md#bootstrap-current) · [C2/C3、G2/G3、A2/A3 对照结果](docs/项目概览与进度.md#current-bootstrap-evidence)
