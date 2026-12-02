# VM与自举性能改造分析

更新于 2026-11-28。本文维护原生发布路线、自举提速计划和支持排序的实测结论。两条路线分别验收，目前都从 Windows 出发。完整实验过程见[项目记忆索引](../.codex-sync/knowledge/bootstrap-performance/INDEX.md)。

## 0. 当前进度

### 0.1 当前状态

- **原生发布路线**在 Windows 已通过 N2.1–N2.5 与 N3.1–N3.5，并已在第二台独立实体机完成更新后 15 模块 `huaBin` 搬移、跨机字节复现、`hua run --release` 与增量缓存复验。覆盖任务快照、清理、控制、多 worker、File IOCP、整次发布缓存、按模块增量发布与便携 ZIP 发行。Hua 自举已覆盖可快照记录和捕获外层变量的局部异步递归。
- **自举提速路线**已完成 C04 能力分析算法改造（50-bit 内联单元素分解式短 ID 来源池 `selfhost/origin_pool.hua`、模块只读操作表 `UnitPlan`、按字段返回需求 `demand`、按类型 `alias_gen` 与批量别名缓存、Kosaraju 自底向上 SCC 局部不动点求解），已落盘 `selfhost/` 与 `huaBin/` 并通过双端同输入验收、206 项 A07/C04 差分、9 项 C04 白盒/契约单测及两台实体机一致的 15 模块 `C2 == C3` 固定点。非 C04 阶段（`325.4M` 步）现已超过 C04（`299.3M` 步），后续可按新剖析决定非 C04 阶段或 VM 值/GC 优化。

### 0.2 最近的 Windows 验收基线

完整编译阶段对照已完成。VM 为 586.797 秒，原生为 83.390 秒。C04 能力分析占 VM 阶段墙钟 88.52%，占原生 94.14%。两条路径产物与验收 C3 逐字节一致。[分阶段实测](../.codex-sync/knowledge/bootstrap-performance/runs/2026-11-18-full-selfhost-phase-profile.md)

N1 的 Windows 完整自身复验和同步动态操作审查已完成。87 项原生／VM 差分与 12 项拒绝检查通过。下表来自 2026-11-18 的验收，输入均为完整自举编译器入口 [selfhost/archive_main.hua](../selfhost/archive_main.hua)。

| 环节 | 墙钟时间 |
|---|---:|
| 宿主生成完整编译器 C++ | 78.187 秒 |
| Clang 编译并链接原生编译器 | 163.438 秒 |
| 宿主构建 VM 种子 HUAB | 76.275 秒 |
| 已构建的原生编译器编译自身，输出 HUAB | **48.969 秒** |
| VM 加载种子编译同一输入，输出 C2 HUAB | **308.588 秒** |
| VM 加载 C2 再编译同一输入，输出 C3 HUAB | 319.607 秒 |

原生和 VM 跑的是同一套 Hua 编译器逻辑。原生程序由带类型 AST 生成的 C++ 经 Clang 构建，运行时关闭计步。VM 执行种子中的字节码，使用 compiler 预算配置。48.969／308.588 秒各为一次墙钟实测，约 6.30 倍，包含运行与产物写出，各自的种子／可执行文件准备时间单列。

原生产物、C2 和 C3 逐字节一致。HUAB 格式 7、ABI 1，4,195,418 字节、62,599 条指令。C2 执行 1,132,389,837 个预算步，峰值调用深度 52。两条执行路径相差 259.619 秒，目前缺少各阶段及运行时热点的同期归因。N4 仍需完成由 Hua 源码生成原生编译器的闭环。[Windows 验收记录](../.codex-sync/knowledge/bootstrap-performance/runs/2026-11-18-n1-windows-acceptance.md)

### 0.2.1 Windows 跨语言基准（2026-11-18）

同机对照 Lua 5.4.7、CPython 3.12.0、Java 25.0.2、Go 1.27.1 与 Clang 23.1.2 的 C++。七组端到端用例包括空程序、循环、递归、Map、文本、整数容器和 4 MiB 文件。每格 7 次，所有计入统计的输出校验通过。

- **递归 fib(30)**：Hua HUAB 115.42 ms、原生 24.76 ms，Lua 79.12 ms、Python 266.67 ms、Java 111.61 ms、Go 20.92 ms、C++ 15.60 ms。AST 首次达到 60 秒即终止，保留已完成样本并跳过后续 AST 项。
- **预热递归**：三次不同参数计算中，Hua HUAB 103.56 ms、Hua 原生 8.61 ms、Lua 75.23 ms、Python 209.76 ms、Java 5.67 ms、Go 5.60 ms、C++ 3.34 ms。
- **30 万项整数容器**：HUAB 589.60 ms／58.9 MiB，原生 27.86 ms／10.8 MiB。后续 VM 剖析可用此例分离值、List 调用与分配成本。自举性能仍以完整输入归因为准。

[完整时间、峰值工作集、编译数据与边界](../.codex-sync/knowledge/bootstrap-performance/runs/2026-11-18-cross-language-benchmarks.md)

<a id="native-n2-first-milestone"></a>

### 0.2.2 Windows 原生 Task 首个里程碑

N2.1 隔离执行状态及标准库调用数据。N2.2 用 Windows 纤程保存原生栈，复用已有 TaskRuntime 的队列、定时和完成交付。验收覆盖父子物理线程一致、两层普通函数内等待、完成与登记两种顺序、重复等待、字符串快照、异步主函数和错误诊断。[运行时边界](运行时与扩展设计.md#native-task-single-worker)

同步循环、递归与任务定时对照见[实测记录](../.codex-sync/knowledge/bootstrap-performance/runs/2026-11-18-n2-single-worker.md)。

<a id="native-n2-container-tasks"></a>

### 0.2.3 N2.3 容器快照

原生和 Hua 自举前端接受只读标量叶的 Slice、定长数组、List 和 Map。任务启动前递归复制参数，保留原生带类型表示，避免参数经过通用 Value 再拆箱。每次等待沿用 TaskRuntime 的结果深复制，等待方可独立修改结果。同步编译器 C++ 的同源字节对照与本机 SDK 复验见[本轮记录](../.codex-sync/knowledge/bootstrap-performance/runs/2026-11-18-n2-container-tasks.md)。

<a id="native-n2-windows-workers-iocp"></a>

### 0.2.4 N2.4 与 N2.5 Windows 实测

原生固定 8 个任务和 2,000 万轮计算。1／2／4 worker 的中位耗时为 95.24／54.60／37.80 毫秒。实际使用了规定数量的 worker，各任务挂起前后保持同一线程。

128 MiB 文件读取包含进程启动、打开和关闭。7 次交替对照中，阻塞池到 IOCP 的中位耗时从 31.35 降至 25.88 毫秒，端到端样本 P95 从 85.82 降至 41.85 毫秒。峰值线程 16→17，峰值工作集 9.80→10.07 MiB。数据来自本机文件缓存负载。AST、源码 VM、宿主 HUAB、Hua 自举 HUAB 和原生文件内容一致。[本轮记录](../.codex-sync/knowledge/bootstrap-performance/runs/2026-11-18-n2-windows-workers-iocp.md)。

### 0.2.5 N2 Task 收拢省去废弃副本（2026-11-20）

作用域和任务组退出、all / race 收尾可跳过常见数据树的深复制，继续等待终态、输出和诊断。显式 await 仍获得独立结果。Windows 同机每个 Task 75,000 行、四个 Task 的端到端中位数为 HUAB 949.29 → 616.30 ms，原生 679.85 → 342.55 ms，分别下降 35.1% 和 49.6%。峰值工作集分别下降 40.68 和 30.44 MiB。[复现与验收记录](../.codex-sync/knowledge/bootstrap-performance/runs/2026-11-20-n2-task-join.md)

### 0.2.6 N2 按需模块快照和完成投递（2026-11-20）

32 个短任务只读一个模块槽的负载，中位数 25.83 → 15.31 ms。频繁 yield 负载在 1／4 worker 下分别为 138.33 → 67.58 ms 和 127.70 → 66.84 ms。4 KiB 缓存读相同 worker 数的改善约 3%／5%。Task 已开放 Bytes、Optional 和 Result 的首片。其后普通局部闭包的自举缺口已修复并完成四路径复验。本组数据来自先前候选。[当轮记录](../.codex-sync/knowledge/bootstrap-performance/runs/2026-11-20-n2-followup.md)

<a id="native-n2-final-20261120"></a>

### 0.2.7 Windows N2 整体验收（2026-11-20）

七个程序在五条执行路径上一致。108 个原生与 VM 差分及 13 个生成前拒绝通过。真实在途读取消只完成及退休一次。C2／C3 分别为 247.777／251.964 秒，两代逐字节相同，各通过 14 正例与 17 反例。

用最终宿主运行 1／2／4 worker 固定计算，中位数 134.25／98.49／66.46 ms。128 MiB 缓存读取中，IOCP 比阻塞池中位耗时低 21.5%。大结果收拢端到端中位数在原生下降 49.9%，在 HUAB 下降 32.1%。按需模块快照和原生频繁让出在同源 A/B 继续验证有改善。[Windows N2 验收](../.codex-sync/knowledge/bootstrap-performance/runs/2026-11-20-n2-final.md)

<a id="03-下一步"></a>

### 0.2.8 Windows N3.3 原生发布缓存（2026-11-23）

Windows N3.3 已验收。相同输入整次复用 EXE，生成内容相同可复用对象，仅运行库变化可复用对象并重新链接。完整原生生成器冷构建 415.461 秒，删除输出后 0.529 秒恢复同哈希 EXE，生成、编译与链接均跳过。Hello 冷／热为 5.247／0.404 秒。首次逐文件扫描 SDK 的校验成本为 24.730 秒，改用 NTFS 批量标识后，完整热构建的输入校验为 0.388 秒。[记录](../.codex-sync/knowledge/bootstrap-performance/runs/2026-11-23-n3-native-cache.md)

### 0.2.9 Windows N3.4 按模块增量发布

Hua 生成器为逻辑模块、命名声明和枚举成员构造与 Core 全局计数解耦的标识。每个单元的接口包含实际引用的函数、全局声明和具名类型，以及布局的传递依赖。类型复制与装箱函数由定义模块提供。多模块程序由启动单元显式按 C05 顺序执行初始化，单模块程序合并启动代码。

整次 EXE 检查仍优先。未命中时重新进行全程序语义分析和降级，按模块 C++ 与其生成接口内容复用对象，按有序对象摘要和工具链链接。工具链指纹在构建期间变化时，构建失败并保留上次产物。单文件协议用于旧生成器兼容与同机对照。

完整原生生成器首次编译 13 个对象，用时 385.679 秒。仅修改词法器实现后重编 `lexer.hua` 一个对象，用时 70.031 秒。修改实际 `Token` 布局并由 Parser 读取新字段时只重编 Lexer 和 Parser。 整次命中恢复同哈希 EXE 用时 0.564 秒。[验收](../.codex-sync/knowledge/bootstrap-performance/runs/2026-11-23-n3-module-objects.md)

同机同源码和同一生成器下，词法器改动的单翻译单元构建为 398.737 秒，模块增量为 70.031 秒，加速 5.69 倍。采样进程树峰值从 2,126 MiB 降至 234 MiB。增量与干净分模块构建的 EXE 同哈希。两模块小程序无缓存构建中位数从 3.622 秒增至 8.754 秒，首次构建继续由 N3.5 优化。

### 0.2.10 Windows N3.5 原生发行

Hello 和标量两模块冷构建中位 0.784／0.798 秒，EXE 约 0.46 MiB。带容器两模块中位 1.960 秒、最大 2.013 秒，EXE 为 1.84 MiB。正式 ZIP 通过本机搬移，四类工作负载完成原始 PE 字节复现。[实测](../.codex-sync/knowledge/bootstrap-performance/runs/2026-11-24-n3-5-windows-release.md)

### 0.2.11 C04 能力分析算法改造（2026-11-24）

以 `349b79c` 冻结的 14 模块 `archive_main.hua` 闭包为同输入对照（未改 C++ 运行时，普通计时与独立分阶段计时分离）：

- **因果归因**：基线 C04 占 VM `934.62M / 1,260.05M` 步（`74.17%`），纯无效重访仅 `14.40%`（单改失效上界 `1.17×`），`48.59%` 为仅来源集合增长导致的宽集合展开与合并，Top-3 函数（`capabilities.statement`、`expression_body`、`analyze`）占 `71.77%`。
- **核心改动**：(1) 新增 `selfhost/origin_pool.hua`，用 50-bit `View.oid` 将参数来源 `poid`、局部站点 `lsite` 与规范局部集 `loid` 分解编码并内联单元素集合，使调用点局部重标由逐原子展开降为 O(1) 整数运算并大幅压低堆 `map` 数量；(2) `selfhost/capabilities.hua` 一次性提取每模块只读操作表 `UnitPlan`（`[]NodeOp`）与预缓存标准库签名；(3) 实现按字段返回需求 `demand`（丢弃 / 全量 / 单字段 `#@field`）、按类型版本化 `alias_gen` 与批量别名缓存、`note_prefix` O(1) 去重与纯标量调用快径；(4) `analyze()` 改为 Kosaraju 自底向上 SCC 局部不动点求解，保留 32 轮保守回退、首错位置与预算语义。
- **普通无埋点双端实测**（HUAB 逐字节一致 `db6dcfcc3d8f0ad1...`）：
  - 原生整次编译：`52.256s → 16.822s`（**`3.11×`**，CPU `16.031s`，峰值 `175.38 → 128.22 MiB` 降 `26.9%`）。
  - VM 整次编译：`266.516s → 130.835s`（**`2.04×`**，CPU `126.547s`，步数 `1,260.05M → 624.77M` = **`2.02×`**，峰值 `963.85 → 925.83 MiB`）。
- **独立 C04 阶段独占墙钟对照**：原生 C04 `62.608s → 9.210s`（**`6.80×`**），VM C04 `336.173s → 73.469s`（**`4.58×`**），VM C04 步数 `934.62M → ~299.34M`（**`3.12×`**）。
- **正确性与自举固定点**：`capability_c04_tests.py`（`--unbounded`）`206/206`（`3,670` 检查）四路径及 C++ 类型预言机通过；`capability_dependency_tests.py` 通过；更新后 15 模块 `selfhost/` 达成 `C2 == C3` 逐字节固定点（原生 `C2` `17.185s`，VM `C3` `166.628s` / `682.34M` 步，`566b7a698e394c9f...`）。Iter 1 及被否决的 Iter 2 等完整过程见[本轮实测记录](../.codex-sync/knowledge/bootstrap-performance/runs/2026-11-24-c04-incremental-dataflow.md)。
- **P0 收尾与第二台实体机同步（2026-11-25）**：适配 3 项 C04 白盒单测后 9 项相关 CTest 全部通过；在第二台 Windows x64 实体机重建并更新 `huaBin/`，完整原生生成器 C++ 生成阶段由旧版 `30.157s` 降至 `6.412s`（`4.70×`），`G1 == G2` PE 与 C++ 逐字节一致，原生 `C2`（`6.620s`）与 VM `C3`（`61.855s`、`682,337,327` 步）跨实体机逐字节复现同一 `566b7a698e394c9f...` 产物，仓库外候选编译器冷重建 `113.680s`。[验收记录](../.codex-sync/knowledge/bootstrap-performance/runs/2026-11-25-p0-c04-tests-and-huabin.md)

### 0.2.12 对标 C++ `-O2` 性能改造第一批验收（2026-11-28）

在 AMD Ryzen 7 9700X（Windows 11 x64，Clang `23.1.2 -std=c++20 -O2 -DNDEBUG -static`）建立 9 项冷启动端到端与 4 项进程内预热纯计算内核的跨语言基准，并完成第一批原生性能改造：

- **核心改动**：(1) `native_scalar.hpp` / `native_rt.hpp` / `selfhost/native_cpp.hua` 原位内联整数位运算（`& | ^`）、移位（`<< >>`，保持 `E4002`/`E4005`）、整数快速幂（`**`）、非负 `floor_div`/`mod` 无分支快径及头文件内联 `enter_scalar`/`leave_scalar`，放开 `supports_scalar()` 位运算白名单并消除纯表达式的 `({...})` 块包裹以恢复 Clang 值域分析；(2) `std.list` 剩余 11 项函数与 `std.bytes.{len,at}` 全部迁入类型化内联（`std.list` 23/23 清零桥接），`list.sort` 对 `List<int>`（`N >= 256`）采用翻转符号位的 8-bit 空趟跳过基数排序，并在 `emit_call()` 融合 `unwrap(list.get/append/set)` 与 `unwrap(bytes.at)` 消除 `Result` 临时包装与容器句柄引用计数拷贝；(3) 静态识别无 `mut` 借用与成员左值定址的纯值结构体，去除 `RecordStorage` 包装直出扁平 C++ POD `struct`。
- **同机对标 C++ 实测**：
  - 预热整数位运算与整除循环 `02_int_loop`：`122.064 ms → 4.549 ms`（**`26.8×` 提速**，追平 C++ `-O2` 的 `4.531 ms`，静态 EXE 由 `2.13 MiB` 降至 `0.46 MiB`）；
  - 预热 10 万整数排序 `09_sort_algo`：`27.393 ms → 0.942 ms`（**`29.1×` 提速**，**反超 C++ `std::sort` `1.935 ms` 达 `2.05×`**，端到端峰值内存 `27.29 → 9.33 MiB`）；
  - 端到端耗时同步大幅下降：`08_file_io` `27.28 → 11.40 ms`（`2.39×`）、`03_fib_rec` `22.94 → 13.48 ms`（`1.70×`）、`04_list_vec` `18.97 → 12.53 ms`（`1.51×`）、`07_struct_compute` `18.10 → 13.29 ms`（`1.36×`），上述各项均已快于同机 Go `1.22`。
- **正确性与不动点**：重建 `huaBin/` 达成 16 模块 `G1 == G2` PE/C++（`0353c36b...` / `1c8eb764...`）与 `C2(9.635s) == C3(98.459s, 873,558,023 步)` HUAB 逐字节不动点（`d1ccd905...`）；`stdlib_contract` CTest 及 `tests/native_perf_batch1_tests.py`（四路径 + 10 项运行时错误码对照）全部通过。[第一批实测记录](../.codex-sync/knowledge/bootstrap-performance/runs/2026-11-28-native-perf-batch1-vs-cpp.md)

### 0.2.13 当前 Hua 与 C++、Go、Java 同机复测（2026-11-28）

- Windows 同机采集 11 项进程端到端、9 项预热、1／2／4／8 worker、构建和内存。预热整数 Hua 原生 4.61 ms，C++ 4.56 ms。10 万整数排序 Hua 0.74 ms，C++ 标准排序 1.79 ms、同算法基数排序 0.64 ms。固定 8 作业下原生 1 → 8 worker 提速 5.59 倍。
- 字符串键 Map、拼接拆分和每轮带 float(int) 的递推仍有差距。浮点同结果对照移除逐轮通用转换后，原生端到端 226.22 → 18.57 ms。每个样本核对结果，64 MiB 文件另逐次比对 SHA-256。[跨语言实测](../.codex-sync/knowledge/bootstrap-performance/runs/2026-11-28-cross-language-current.md)


### 0.2.14 HUAB 寄存器位运算与结构体直建（2026-11-28）

- 寄存器 VM 补齐 int 位运算与非负除法快径。整数循环预热 200.48 → 74.81 ms，计步一致。诊断确认 1,500 万次位运算命中。
- 寄存器和栈式 VM 共享标量记录构造计划。结构体预热 371.07 → 219.83 ms。两套 VM 分别命中 500,001 次直建，常规构造和物化都为 0。
- 两步 C3 都和固定 C2 逐字节相同。Lexer 模块输出一致，墙钟 0.571 与 0.567 秒。寄存器差分、值拷贝及 A07 能力合同通过。[实测记录](../.codex-sync/knowledge/bootstrap-performance/runs/2026-11-28-huab-register-bitwise-plain-record.md)

### 0.2.15 HUAB 整数列表连续存储（2026-11-28）

- List<int> 采用连续 int64_t 缓冲区。列表、堆、回调、任务快照和原生桥接入，GC 跳过标量元素。
- 30 万项列表峰值工作集 58.34 → 14.55 MiB，端到端 239.89 → 241.15 ms，预热 223.47 → 212.67 ms。校验值和计步一致。整数循环反序复测 75.86 → 80.57 ms。
- 固定 C2 编译 origin_pool.hua 产物一致。16 模块 C2 与 C3 逐字节一致。18 项定向 CTest 与原生列表桥通过。[实测记录](../.codex-sync/knowledge/bootstrap-performance/runs/2026-11-28-huab-int-list-storage.md)

### 0.2.16 HUAB 寄存器列表融合、PlainRecord 标量传播、对齐修复与原生 `float(int)` 直发（2026-11-28）

- **对齐修复与 `ListData` 快径**：为 `src/register_vm.cpp` 增加 `-falign-functions=64 -falign-loops=32` 消除上轮 `+6%` 对齐回退；`ListData` 缓存 `int_storage`、`binary_stdlib.cpp` 补齐 `List<int>` 标量快径。预热整数循环 `w02_int_loop` 由 `80.08 ms`（`step2a`）/ `75.83 ms`（`step2`）降至 **`68.22 ms`**（`-14.8%`，反超 `step2` `10.0%`）。
- **寄存器 VM `list.* + unwrap` 标量融合（Step 2B）**：新增 `R::ListLen`/`ListGetI`/`ListSetI`/`ListAppendI` 与 `VLoad` 消除，失败/只读/非整数无损回退原路径。30 万项列表预热 `w04_list_vec` 由 `214.62 ms` 降至 **`16.04 ms`（`13.4×` 提速）**，端到端 `225.84 → 28.55 ms`（`7.9×`），保持 `14.52 MiB` 峰值工作集。
- **寄存器 VM `PlainRecord` 标量字段传播与直建快径（Step 2C）**：传播 `PlainRecordLayout*` 并新增 `R::PlainMakeStruct`/`PlainInitField`/`PlainBind`/`PlainField`，消除循环内 `enforce_type` 装箱与下游 `VBinary`。50 万次结构体预热 `w07_struct_compute` 由 `222.38 ms` 降至 **`90.89 ms`（`2.45×` 提速）**，端到端 `238.10 → 103.87 ms`（`2.29×`）。
- **原生 `float(int)` 直发**：`selfhost/native_cpp.hua` 对 `int`/`float` 参数的 `float(x)` 直发 `static_cast<hn::F>(x)`；300 万次浮点循环预热 `w10_float` 由 `216.58 ms` 降至 **`8.23 ms`（`26.3×` 提速，追平 C++ `-O2` `8.10 ms` / Go `8.26 ms` / Java `8.16 ms`）**，端到端 `230.93 → 18.49 ms`。
- **正确性与不动点**：9 项 VM/运行时回归、`huaBin/` 16 模块 `G1 == G2` C++（`56152bac...`）与 `C2(9.02s) == C3(100.62s, 868,695,635 步)` 逐字节不动点（`d1ccd905...`）及 5 项 SDK 回归全过。[实测记录](../.codex-sync/knowledge/bootstrap-performance/runs/2026-11-28-huab-vm-list-struct-native-float.md)

### 0.2.17 原生 format_int 类型化直调（2026-11-30）

- 原生生成器直接调用与宿主共享的整数格式化逻辑。进制 2–36、整数极值和 E4003 诊断通过对照。
- Map 预热 36.57 → 10.25 ms，拼接拆分预热 30.28 → 15.03 ms。七组原生交替样本使用本轮固定夹具。huaBin 已同步并通过四路径回归。[实测记录](../.codex-sync/knowledge/bootstrap-performance/runs/2026-11-30-native-format-int.md)

### 0.2.18 原生字符串和 VM 七步优化（2026-12-01）

- 临时整数格式化键、24 字节 Str 短串内联、split 和八项字符串直调完成。原生 Map 预热 10.20 → 3.96 ms，拼接拆分 14.71 → 8.33 ms。
- 完整编译输入中能力分析占已计时阶段约 66%，通用列表追加 255.5 万次。VM 采用 PlainRecord 传返和字符串视图 Map 查询，撤回常量倒数整除。
- C2/C3 逐字节相同。基于归因暂缓默认 musttail 与 JIT。[实测记录](../.codex-sync/knowledge/bootstrap-performance/runs/2026-12-01-native-and-vm-seven-steps.md)

### 0.2.19 C/C++ 1.20 倍目标前置排查（2026-12-01）

- 同批 `-O2` 对照，Hua 原生整数为较快 C/C++ 的 1.01 倍，Point 2.06 倍，List 1.40 倍。Map 与字符串已低于此次 C++ 对照，C 基线待补。当前 HUAB 五项为较快已测对照的 4.43–39.52 倍。
- Point 仅强制内联、保留诊断和检查，生成代码副本 3.66 → 1.38 ms。List 副本仅省本地固定长度负载中可证明冗余的列表检查，保留修改版本号，2.47 → 2.09 ms。正式生成器未实施。
- 原生直跑命中缓存仍约 104–112 ms，独立 EXE 约 11–17 ms。命中构建回执中校验约 39–40 ms，独立 SDK 快照子命令约 23 ms。C/C++、两条 VM、原生和对照实验的样本见[排查记录](../.codex-sync/knowledge/bootstrap-performance/runs/2026-12-01-c-1p2-audit.md)。

### 0.2.20 C/C++ 1.20 倍实施与验收（2026-12-01）

- 正式原生生成器内联小型按值函数，对局部 `List<int>` 循环提交一次入口检查，保留原诊断、版本号和失败回退。同批 Point 3.666 → 1.378 ms，List 2.442 → 2.081 ms，分别为较快 C/C++ 的 0.78×、1.195×。C Map 补测通过，C 字符串补测尚未达到目标。
- 发布缓存传输三组 SHA-256 摘要，命中直跑约 109–111 ms，距离直接 EXE 仍约 97–98 ms。同盘临时路径没有收益。
- HUAB 独立 AOT 原型运行完整整数、Point 入口，分别为 C 的 1.01× 和 1.09×。覆盖同路径源码替换、负整除、溢出、除零和不支持指令拒绝。测试入口仍为实验工具。
- 本地 huaBin 已更新。7 个四路径正例、16 个负例、缓存与直跑回归通过。VM C2/C3 逐字节一致，原生生成器 G1/G2 的 C++ 与头文件一致。[验收记录](../.codex-sync/knowledge/bootstrap-performance/runs/2026-12-01-c-1p2-implementation.md)

### 0.2.21 普通 run 整数热循环验收（2026-12-01）

- 验收入口以 `hua run <file.hua>`、`hua run <file.huab>` 为准。普通 `run` 在共享寄存器 VM 内编译已证明纯标量的热点。本地 huaBin 复测普通源码和 HUAB 内核分别为 4.950／5.011 ms，对应较快 C/C++ 的 1.088×、1.102×；同宿主关闭热循环的 HUAB 内核为 64.100 ms。首次单轮端到端为 26.274／18.943 ms，另四项尚待处理。
- 区间推导消除溢出检查，等步数路径在循环外计步。迟发溢出、负余数、超限及归档差分通过，完整 C2/C3 字节和预算步数一致。本地 huaBin 已同步。[验收记录](../.codex-sync/knowledge/bootstrap-performance/runs/2026-12-01-direct-run-integer-tier.md)

### 0.2.22 普通 run `PlainRecord` 固定布局结构体 + 整数 `range` + 直接调用热点验收（2026-12-01）

- 共享寄存器 VM 原生热循环层（`src/register_native.hpp`、`src/register_vm.cpp`）新增全 `int`/`bool` 固定布局 `PlainRecord` 标量替换（SROA）、`for i in 0..n`（`R::IterNext`）与动态上界 `[1, 2^30]` 守卫、小型无环纯直接调用内联（最多 4 层，保留 `call_headroom` 与 `peak_calls`）及精确指令步权计步，并保留前缀 `PlainRecord`/`RangeInit` 区间事实以消除循环内溢出检查。
- 同机 200 万次迭代 4 字段 `Point` + `step(p, i)` 对照 Clang 23.1.2 `-O2 -static`：取模版 `point_mod_2M` 源码 `8.126 ms`（`1.000×` C++ `8.127 ms`）、HUAB `8.242 ms`（`1.014×`，相对关闭热循环 `486.9 ms` 提速 `59.1×`）；纯位掩码版 `point_mask_2M` 源码 `1.520 ms` / HUAB `1.526 ms`（相对 `456.1 ms` 提速 `298.9×`）。
- `register_vm_tests.py` 46/46（含 5 项新增 `PlainRecord`/嵌套调用/迟发 `E4002`/预算与调用深度 `E4099` 精确计步差分）、4 项定向 CTest、完整 16 模块 `C3` 自举（`d1ccd905...`，`868,695,635` 步，`peak_calls 53`）与 `native_perf_batch1_tests.py --sdk huaBin` 全过；本地 `huaBin` 已同步。[验收记录](../.codex-sync/knowledge/bootstrap-performance/runs/2026-12-01-direct-run-plain-record-call-tier.md)

### 0.2.23 普通 run 进程内轻量 `X64Emitter` 替换 Wasmtime 与 `List<int>` 零装箱热循环验收（2026-12-01，Step 0 + Step 1）

- **稳定 ABI 与进程内发射器**：新增 `include/hua/runtime_abi.hpp`/`src/runtime_abi.cpp` 冻结 48B `HuaListI64Header`、`NativeVmCtx` 与 `hua_rt_list_i64_grow`；新增零依赖 `src/x64_emitter.hpp`（严格 W^X 4 KiB 分页 `CodeArena` + 轻量 `X64Emitter`），彻底替换 `src/register_native.hpp` 中的 Wasmtime 路径，接入硬件 `jo` 溢出检查、编译期证明精确的 64 位无符号常量乘法逆元除法/取模、多段顺序热循环独立编译（循环退出写回）及 `List<int>` 写循环部分提交去优化。
- **同机 9 轮预热对照 Clang 23.1.2 `-O2 -static`**：
  - `int_loop_5M`：HUAB `12.374 ms` / 源码 `12.727 ms`（**`0.99× / 1.01×` C++ `12.550 ms`**，原 Wasmtime `16.782 ms`）；
  - `point_mod_2M`：HUAB `6.024 ms` / 源码 `5.966 ms`（**`1.05× / 1.04×` C++ `5.715 ms`**，原 Wasmtime `6.935 ms`）；
  - `list_vec_300k`（30 万项 3 循环）：HUAB **`1.505 ms`** / 源码 **`1.495 ms`**（**`0.66×` C++ `2.277 ms`、反超 `1.52×`**，相对原 Wasmtime `15.607 ms` 提速 **`10.4×`**，首轮 `1.83 ms`）。
- **正确性与自举**：`register_vm_tests.py` **51/51**（新增 5 组 `List<int>` 正/负例与迟发 `E4002` 部分提交去优化，双入口精确步数一致）、5 项定向回归、完整 16 模块 `C3` 自举（`d1ccd905...`，`868,695,635` 步，`peak_calls 53`）与 `native_perf_batch1_tests.py --sdk huaBin` 全过；本地 `huaBin` 已同步。[验收记录](../.codex-sync/knowledge/bootstrap-performance/runs/2026-12-01-inproc-x64-step0-step1.md)

### 0.2.24 普通 run `HuaMapHeader` / `HuaStr` / `HuaBufHeader` 快路径与 `MapEntries` 扁平存储验收（2026-12-01，Step 2）

- **稳定 C ABI 与扁平 Map 存储**：冻结 24B SSO `HuaStr`、48B `HuaMapHeader`、32B `HuaBufHeader` 与 10 项零装箱 `extern "C"` 帮手（`runtime_abi.{hpp,cpp}`）；在 `MapEntries` 内新增 `FlatIntSlot`（`map[int]int`）与 22B 内联 SSO `FlatStrSlot`（`map[string]int`），按需透明物化且 GC 跳过扁平标量 Map 边扫描。
- **寄存器 VM 与 `X64Emitter` 扩面**：支持符号串 `"prefix" + format_int(n, 10)` / `str(n)` 零堆分配消除、`m[k] = v` / `maps.get_or` / `has` / `unwrap(m[k])` / `buffer.write_{str,int}` 直降 x86_64 帮手调用、最内层嵌套循环编译与 `return_mode = false` 自动回退。
- **同机 9 轮预热对照 Clang 23.1.2 `-O2 -static`**：
  - `map_str_50k`：HUAB **`12.291 ms`** / 源码 `13.357 ms`（**`1.12×` C++ `10.992 ms`**，较 Step 1 `42.239 ms` 提速 **`3.44×`**）；
  - `map_int_100k`：HUAB **`12.343 ms`** / 源码 `13.541 ms`（较 Step 1 `43.201 ms` 提速 **`3.50×`**）；
  - `buf_str_100k`：HUAB **`7.938 ms`** / 源码 `8.026 ms`（较 Step 1 `28.570 ms` 提速 **`3.60×`**，其中 10 万次 Buffer 写入循环由 `24.0 ms` 降至 **`1.77 ms`、`13.6×`**）。
- **正确性与自举**：`register_vm_tests.py` **55/55**（新增 4 组 Map/Buffer 正负例，双入口精确步数一致）、7 项定向回归全过；完整 16 模块 `C3` 自举墙钟由 `118.21 s` 降至 **`83.932 s`（-29.0%）**，产物与步数逐字节一致（`d1ccd905...`，`868,695,635` 步）；本地 `huaBin` 已同步并通过 `native_perf_batch1_tests.py --sdk huaBin`。[验收记录](../.codex-sync/knowledge/bootstrap-performance/runs/2026-12-01-inproc-x64-step2-map-str.md)


### 0.2.27 P1 阶段收口：深调用 1024、Map/Buffer 达标与 `huaBin/` 同步（2026-12-02）

- **深调用与栈安全（`HUA-D041`）**：Windows 默认与 `compiler` 调用深度上限提高至 `1024`，寄存器按分段按需扩容，方法级 JIT 按可用原生栈选择执行路径；`deep-scalar`/`deep-record`/`deep-overflow` 在 `interpret`/`run`/`run --release` 三路径一致通过。
- **容器基准达标（`HUA-D028`）**：标量扁平 Map 读取直达与安全计数循环预分配、`Buffer` 直线计数循环批量提交与单字节 `split` 快径落地；同机 Clang `-O2` 30 样本中位数：`map[int]int` **`1.168×`**（`10.146` vs `8.689 ms`），Buffer 写+拆分 **`1.010×`**（`3.028` vs `2.999 ms`），两项均达 `≤ 1.2×` 目标。
- **自举热点与 `huaBin/` 同步**：保留 C04 双站点整数键、调用点字段投影、AST 边界复用、`types.hua` 变更写回过滤与分支句柄转移及 `MapEntries::copy_values`；实测 `fork_values` 在纯净交错 A/B 中无墙钟净收益已撤回（99.1% 步数仍在通用 `RegisterVM` 解释器中，后续自举提速需转向 VM 执行层/JIT 覆盖真实代码）。已同步 `huaBin/`（97 项清单哈希校验通过），重建原生 `hua-generator.exe`（`20ab91e8...`）与 `hua-archive.exe`（`de6ec45a...`），达成 `C2(34.76 s) == C3(147.20 s, 863,138,598 步)` 逐字节不动点（`c1275b1d...`），`register_vm_tests.py` 66/66 与 CTest `register_vm`/`huac_cache`/`stdlib_contract` 3/3 通过。[P1 整体验收记录](../.codex-sync/knowledge/bootstrap-performance/runs/2026-12-02-p1-integrated.md)

### 0.2.26 HUA-D040 预算与缓存修复（2026-12-02）

方法级 JIT 改为每条指令执行前扣步。原复现从 JIT 的第 5 行、1,000,004 步修正到解释器一致的第 6 行、1,000,001 步，第二个差分用例验证预算耗尽前的输出。磁盘 `.huac` 机器码和伴随字节码停止加载与写入，旧版缓存直接失效。下节命中收益属于旧版历史数据。当前逐指令检查的性能影响待同机复测。[验证记录](../.codex-sync/knowledge/bootstrap-performance/runs/2026-12-02-d040-jit-budget-and-cache.md)

补验发现并修复最小有符号整数取余与整除诊断差异。方法级和循环 JIT 的执行报告新增实际进入机器码的次数及计步，容器写入循环禁止在同次迭代中提交后回退重放。原生发布缓存默认旁路，对显式授权目录保留增量构建。[补验与基线记录](../.codex-sync/knowledge/bootstrap-performance/runs/2026-12-02-d040-follow-up-p1.md)

### 0.2.25 方法级 x86_64 编译、`.pclntab` 与 `.huac` 持久化编译缓存验收（2026-12-02，Step 3）

- **方法级编译与 `.pclntab`**：冻结 96B `MethodVmCtx` 与 `RuntimeSymbolId` 重定位符号表；`X64Emitter` 新增 `call_rel32`、`mov_imm64_reloc`、`PcLnEntry` 与 `CodeArena::publish_relocated()`；新增 `include/hua/method_jit.hpp` / `src/method_jit.cpp` 支持闭合标量调用图（含递归/互调、硬件 `jo`、精确基本块计步与 `call_depth`/`peak_calls`）及 `.pclntab` 二分查找冷路径 `called from` 诊断还原。
- **`.huac` 持久化编译缓存**：新增 `include/hua/huac.hpp` / `src/huac.cpp` 并接入 `hua run`（`src/main.cpp`）。采用 64B `HuacHeader` + 闭包清单（`size`/`mtime_ns`/`SHA-256`）+ `.text`/`.rodata`/`.reloc`/`.pclntab`，支持 Tier 1（直接加载执行，跳过前端与 VM）与 Tier 2（多模块 `.hua` 字节码缓存），支持 `HUA_CACHE_DIR`、`HUA_NO_HUAC=1` 与损坏回退自愈。
- **同机实测**：
  - 10 模块 250 函数 `.hua` 冷启动：`39.489 ms` → **`9.455 ms`（`4.18×`）**，持平空 C++ `-O2` EXE 进程启动（`9.689 ms`），进程内 `.huac` 校验+加载+执行 `< 1 ms`；
  - 递归 `fib(32)`（705 万次调用）：寄存器解释器 `110.899 ms` → 无缓存 MethodJit `28.625 ms` → **`.huac` 命中 `21.766 ms`（`5.09×`）**；
  - 完整 16 模块 `C3` 自举墙钟由 Step 2 的 `83.932 s` 再降至 **`77.695 s`（-7.4%，较 Step 1 累计 -34.3%）**，产物与步数逐字节一致（`d1ccd905...`，`868,695,635` 步，`peak_calls 53`）。
- **正确性与回归**：`tests/huac_cache_tests.py` **8/8**、`register_vm_tests.py` **55/55**、`concurrency_tests.py` **69/416** 与 Step 2 三项预热基准零回退全过；本地 `huaBin` 已同步。[验收记录](../.codex-sync/knowledge/bootstrap-performance/runs/2026-12-02-inproc-x64-step3-huac-cache.md)
- **2026-12-02 复核勘误与已知缺陷（已登记 `HUA-D040` / `HUA-D028`）**：
  1. **方法级 JIT 预算耗尽不精确**：基本块入口一次性扣减整块步数，实测预算耗尽时报告 `1,000,004` 步且报错行偏至块首（解释器为 `1,000,001` 步与精确行），块内超限前 `print` 可能丢失；原“精确基本块计步”仅在正常完成时成立，需在 P0 修复并补差分用例。
  2. **`.huac` 信任边界与版本键缺口**：Tier 1 `key_hash` 为无密钥 SHA-256（可被写缓存目录的进程伪造执行任意机器码），且 `abi_hash` 未纳入编译器构建版本，需在 P0 改用用户本地密钥 HMAC 并并入构建版本。
  3. **测量口径修正**：`C3` `83.932 → 77.695 s` 仅为单次运行对比且方法级 JIT 几乎不覆盖自举代码，不可归因为 Step 3 收益（后续需 ≥ 3 轮交错中位数）；本机空 C++ EXE 启动约 `9.7 ms`，冷启动目标改按“进程内开销 `< 1 ms`”评估；hello `.huab` 命中缓存反而慢约 `1 ms`（`11.36` vs `10.41 ms`）与 `map[int]int`（`2.71×`）、Buffer 写入（`3.17×`）留待后续排查与补齐。[完整评估报告](../.codex-sync/knowledge/bootstrap-performance/designs/2026-12-02-status-and-next-directions.md)

### 0.3 下一步

<a id="cpp-parity-batches-20261128"></a>

#### P1 真实工作负载

16 模块 C3 的三轮交错中位数为默认 VM 131.320 秒、仅关闭方法级 JIT 128.773 秒、原生 17.246 秒。九个产物逐字节一致，VM 均为 868,695,635 步。方法级机器码覆盖约 0.86% 的步数。阶段探针中 C04 能力分析用 72.835 秒，占约 59.5%。按函数主要工作量，先核定来源合并和调用点实例化的输入分布。自举与深调用、Map、Buffer 各自验收。[当前数据](../.codex-sync/knowledge/bootstrap-performance/runs/2026-12-02-d040-follow-up-p1.md)

#### 对标 C/C++ `-O2` 的实施顺序

> **2026-12-01 架构方案已归档**：详见[进程内轻量 x86_64 发射器、宿主容器稳定 ABI 与 `.huac` 持久化编译缓存方案](../.codex-sync/knowledge/bootstrap-performance/designs/2026-12-01-inproc-x64-and-huac-cache-plan.md)（Step 0 冻结 `HuaListI64Header`/`HuaStr` 稳定 ABI → Step 1 进程内 `X64Emitter` 替换 Wasmtime 并接入 `List<int>` 热循环 → Step 2 `HuaMapHeader`/`HuaStr` 扩面 → Step 3 方法级/全模块编译 + `.pclntab` + `.huac` 持久化缓存）。

1. **优先扩展两个普通 `run` 入口（整数 + `PlainRecord`/直接调用稳态已达标）。** 下一步按 Step 0 → Step 1 冻结宿主容器/字符串稳定 C ABI 头并引入进程内轻量 x86_64 发射器打通宿主指针，先吃掉连续 `List<int>` 热循环（保持版本号、无副作用回退与精确计步），随后扩至 `Map` 与 `String`。
2. **单独降低首次运行墙钟。** 对比源码前端、HUAB 加载校验、首次局部编译和已热运行。保持输入与计算语义，报告两个入口的首次和稳态，逐项比较同机最快等价 C/C++。
3. **完整真实负载复核。** 核对自举各阶段、原始计步、超限前的副作用、C2/C3 与峰值内存。逐个能力族扩大共享执行层覆盖。

原第三批设计保留为[历史方案](../.codex-sync/knowledge/bootstrap-performance/designs/2026-11-28-cpp-parity-batch2-batch3-plan.md)。VM Map 节点和临时键仍可独立归因，验收包含升序迭代及稳定引用。

<a id="native-release-route-20261114"></a>

当前总优先级见[Hua 自身工具链与发行目录](设计决策与未决事项.md#hua-owned-toolchain)。N3 的最小可搬移 SDK 已验收，包内 C2/C3 为后续真实负载归因提供完整基线。Windows N2 和 N4.2B／C 已验。C3 在 271.942 秒内重建可生成真实词法器的 Hua 生成器。198 KB 输入使用带类型的字符串切片，四轮交错比较的中位用时从 0.4075 秒降至 0.0765 秒。N4.2D 和 N4.3 两个入口已原生构建，完整 HUAB 同输入下 VM 用时 303.662 秒，原生用时 52.946 秒，产物逐字节一致。N4.4 的 A、B、C 构建总用时分别为 477.641、269.703 和 300.703 秒，三代 C++ 与 B、C 的归档分别一致。[验收记录](../.codex-sync/knowledge/bootstrap-performance/runs/2026-11-21-n4-full-entries.md)[N4.2B／C 验收](../.codex-sync/knowledge/bootstrap-performance/runs/2026-11-21-n4-lexer.md)

#### 原生发布路线 · N2 到 N5

沿用 2026-11-14 已确认的路线。发布后端通过带类型 AST 生成 C++，使用随发行包提供的 Clang／lld。原生发布默认关闭计步，可选在循环回边及调用处检查预算。VM 继续承担快速开发、语义对照、带预算的沙箱及嵌入。其他平台验收暂缓，N2 优先 Windows。

| 阶段 | 实施顺序与交付 | 验收 |
|---|---|---|
| **N2 并发与异步** | Windows N2.1–N2.2 单计算线程和 N2.3 快照与控制均已验。覆盖容器、普通结构体和枚举、模块环境和已知闭包。Hua 自举支持捕获式的局部异步递归。N2.4 原生采用固定纤程归属的 M:N 多核。N2.5 Windows File 读写接 IOCP，按所有权和在途保活协议退休。 | 与 VM 对照返回值、错误、取消和超时。覆盖单次恢复、迟到完成、资源清理、等待不占用计算线程，实测多核并行。 |
| **N3 发布与部署** | N3.1／N3.2 已实现 Windows 原生 SDK、`hua build --release`、生成／编译／链接分段计时和普通应用独立分发。[验收](../.codex-sync/knowledge/bootstrap-performance/runs/2026-11-23-n3-native-sdk.md) | N3.3 整次缓存、N3.4 模块增量已验收。N3.5 在本机验证 Windows ZIP 搬移与原始 PE 复现，标量小程序达到 2 秒和 1 MiB 级目标。完整运行时的应用体积与独立实体机验收继续登记。 |
| **N4 统一带类型 IR 与原生自举** | Hua 从验证后的 C05 核心树生成 C++，已覆盖真实词法器使用的结构体、容器、控制流和 Result。按真实编译器依赖扩大后端，并逐项将可共享的类型化操作纳入 HUA-D009。生成器位于 `selfhost/`，后续由原生产物连续构建自身。 | 同源 HUAB 可复现，字节码与原生程序行为、诊断、退出码通过差分。用 Hua 编译器生成下一代原生编译器，再由下一代完成同源编译并验证产物与行为。 |
| **N5 扩展能力** | VM 嵌入 C API、稳定的扩展 C ABI、WASM 发布、HTTP／JSON 网络应用、parallel／SIMD、AI／Agent 运行时。按能力族推进。 | 各族分别确定接口、兼容和资源合同及验收输入。 |

N2 涉及的任务恢复、取消、预算和资源协议以[运行时与扩展设计](运行时与扩展设计.md)为准。每项原生能力用 `tests/native_backend_tests.py` 对照 VM 的标准输出、诊断及退出码。子集外输入须在生成 C++ 前给出明确诊断并以退出码 2 拒绝。`tests/native_selfhost_tests.py` 提供小规模双后端对照，完整自身验收另按第 2 节执行。

<a id="selfhost-performance-plan"></a>

#### 自举提速路线 · 先减少重复分析，再减少执行成本

1. **完成完整自身输入的阶段墙钟基线。** 固定源文件清单及内容、构建身份、工具链和预算。原生和 VM 分别记录解析／名称分析、类型分析、C04 能力分析、降级、指令生成、栈及产物校验、HUAB 编码、文件发布。记录每段墙钟，VM 同时采集阶段预算步数。嵌套阶段注明包含关系。C04 记录函数体访问数、摘要实际变化数、调用点展开的来源条目数、合并时检查及改变的字段数。诊断计数及 CPU 采样与发布计时分别采集。
2. **先做 C04 调用点按实际依赖失效。** 现有被调用方优先顺序与反向依赖表为起点。调用点记录实际读取的返回来源、写效果或别名等摘要部分，按对应事实的版本判断是否失效。摘要变化只唤起依赖相应变化的调用点及其所在分析单元。递归、未知别名、未知写入和无法证明依赖完整的情况沿用保守重算。验收减少的函数体访问、工作量及耗时，同时检查 A07 只读、别名、写效果与跨函数传播。
3. **再让摘要共享来源关系并按需投影。** 用参数编号、字段路径 ID 与能力标志存共享的不可变关系。调用时绑定实际参数，查询命中具体字段才投影该条路径，稀疏覆盖保存差异。首片只覆盖高频、规则明确的参数字段投影，其他情况保守回退。记录来源展开、字段遍历及临时对象数量。历史数字事实候选的逐字段解码及过滤抵消了收益，当前以真实负载中的工作量下降验收。[数字事实候选](../.codex-sync/knowledge/bootstrap-performance/runs/2026-10-20-c04-direct.md)
4. **按剩余热点选后续改造。** 同一阶段若仅 VM 明显较慢且复制、分配及 GC 仍集中，先对采样点名的结构试做整个不可变结构共享、写入时分离，同时核对可写别名、已发布位置、Task 隔离、GC 计数和回收。若双后端的归档阶段均占明显份额，优先复用校验或生成阶段的格式元数据，合并重复扫描，对连续字段批量编码。每个改动独立对照。紧凑指令、寄存器 VM 或更换 GC 策略由后续剖析和合同核定决定。

### 0.4 Windows 诊断入口

使用本机已构建的 Release `hua.exe`，按实际构建目录调整路径。

```powershell
python perf/run_bench.py --hua tests/build/hua.exe
python perf/ab_bench.py --base tests/build-baseline/hua.exe --new tests/build/hua.exe --repeat 7
```

指令及分配计数使用 `HUA_INTERNAL_PROFILE` 构建与 `perf/count_bench.py`。CPU 采样入口在 `tests/tools/native_profile/`。完整自举的入口、工具链和产物目录见[开发与运行指南](开发与运行指南.md)及[N1 验收记录](../.codex-sync/knowledge/bootstrap-performance/runs/2026-11-18-n1-windows-acceptance.md)。

<a id="9-基于真实负载剖析的优化路线2026-10-22"></a>

## 1. 用于排序的性能证据

| 观察 | 对当前方案的意义 |
|---|---|
| 旧版完整自举跟踪在 5 亿步处截断，C04 已执行 3.61 亿步。调用点来源实例化、来源合并、路径前缀传播各消耗约 4,225 万、2,799 万、2,406 万个独占步骤。 | 当前应测实函数体重访和摘要传播。该截断跟踪说明历史热点，当前完整执行的阶段占比仍待测。[历史跟踪](../.codex-sync/knowledge/bootstrap-performance/runs/2026-10-20-direct-selfhost-trace.md) |
| 被调用方优先的同机同输入 A/B 把步数从 15.70 亿降至 12.76 亿，墙钟从 228.6 秒降至 184.3 秒，产物相同。当前代码已采用该访问顺序。 | 改变分析工作量已带来约 19% 的全流程收益。当前切片针对现有顺序下剩余的失效和传播成本。[历史 A/B](../.codex-sync/knowledge/bootstrap-performance/runs/2026-10-23-p4-s1-callee-first.md) |
| 历史 `ast_pool` 真实编译样本中约有 174 万次结构复制、17 万次字段写入。采样中复制约 28%（含子调用）、GC 约 11%、分发自身约 7.2%、名字查找约 1.9%。 | 优先验证值复制和对象存活成本。采样组有重叠，小型真实负载比例应与完整自身归因分开。[底层剖析](../.codex-sync/knowledge/bootstrap-performance/designs/2026-11-08-vm-lower-layer-review-proposal.md) |
| 叶记录字段体共享降低约 15.5% 的累计申请字节，但 GC 扫描对象约增 19%，真实编译基本持平。作用域复用让算术用例快 1.46 倍，`ast_pool` 为 1.00 倍。 | 同时观测分配次数、GC 扫描与真实负载墙钟，防止搬移开销。[字段体共享](../.codex-sync/knowledge/bootstrap-performance/runs/2026-10-29-value-snapshots.md) · [作用域复用](../.codex-sync/knowledge/bootstrap-performance/runs/2026-11-07-s2-2a.md) |
| 当前归档会扫描指令判定格式，写出时再次遍历并逐字段调用 Buffer。 | 先用归档单独计时决定批处理优先级。[归档实现](../selfhost/archive.hua) |

## 2. 测量与验收

1. **对照负载。** 完整 `selfhost/archive_main.hua` 是决策基准。`ast_pool` 与 `type_rules` 用于快速筛查，适用的同机 A/B 交替运行。记录版本、源文件身份、构建参数、是否计步、墙钟及必要的工作量计数。分开记录准备种子、生成 C++、Clang 构建与运行编译器的时间。
2. **同源产物及诊断。** 新旧编译器处理同一冻结输入，核对 HUAB 字节、校验和、独立 reader、回执、诊断及退出码。对非法输入确认能力检查拒绝且不发布产物。运行相关 A07/C04 正反例及 AST、源码 VM、无源码 HUAB 对照，同步原生路径加入差分。算法优化记录预期减少的预算步数，运行时切片核对原逻辑计步和故障位置。
3. **代际验收。** 对更新后的编译器源码重新生成种子，完整运行 C2、C3，核对同源 C2=C3，在隔离副本上移走编译器源码后，验证已有 HUAB 仍可加载并编译示例。原生编译器输出的 HUAB 与同源 VM 产物比较。
4. **预算与放行。** 完整自身每个受监督进程的墙钟上限为 600 秒，VM compiler 配置为每个执行器 1000 亿步、调用深度 128。首次严重超时即停止该验收链路，保留最后阶段、步数和诊断。候选需在真实负载上产生可重复的工作量和耗时改善，独立记录语义边界及退化，避免按单个微基准放行。

## 3. 历史记录索引

<a id="asm-vm-feasibility-20261127"></a>

### 3.1 汇编重写 VM 底层可行性与替代方案评估（2026-11-27）

基于本仓实测剖析（真实编译中纯字节码分发仅占 `~7.2%`–`12%`，而 `Value` 复制/COW/析构分派、堆分配、`enforce_type` 字符串类型检查与 GC 扫描合计占 `>75%`）及现有 `--release` 原生后端对比（`fib` `12×`、整数容器 `21×`、自举编译 `7.8×`），评估结论如下：

- **预期收益**：手写汇编直接线索化分发仅在纯标量微基准上可提速 **`1.8×–3.0×`**；在真实编译与容器应用负载上端到端仅约 **`1.05×–1.20×`**，且永远无法逼近 `--release` 机器码。
- **核心技术难度与跨平台影响**：(1) 需先将 `src/vm.cpp` 的 C++20 协程帧改为无栈显式堆帧；(2) Windows SEH（`.seh_*`）、Linux DWARF（`.cfi_*`）与 macOS/iOS ARM64 Compact Unwind 异常展开表极易出错，否则 C++ `Diagnostic` 抛异常直接崩溃；(3) 紧耦合 48 字节 `Tagged` `Value` 布局导致维护脆弱；(4) 跨平台需同步维护 Win64 / SysV x64 / Apple ARM64（注意 iOS 禁用运行时 JIT 但允许静态编入的 AOT 汇编解释器，且严禁触碰 `x18`）至少 3 套汇编。
- **结论与三级推荐替代路线**：**现阶段不建议直接手写多平台汇编重写 `vm.cpp`**。优先按投入产出比执行：(1) 利用固定工具链 Clang 23 的 **`[[clang::musttail]]` 尾调用线索化分发**改造 `register_vm.cpp`（一份 C++ 代码覆盖 Windows/Linux/macOS/iOS 且自动生成正确展开表，可获汇编分发 85%–90% 收益）；(2) 实施 **`TypeId` 整数驻留**并扩大 `register_vm` 对结构体/闭包/外部调用的覆盖，直击 75% 非分发瓶颈；(3) 若远期布局完全冻结后确需极致解释器速度，采用单源小型汇编生成器（OfflineASM 思路）仅生成 ~30 条纯标量热指令。详见[深度分析原文](../.codex-sync/knowledge/bootstrap-performance/designs/2026-11-27-step5-decoupling-and-asm-vm-analysis.md)。

<a id="execution-storage-priority2"></a>
<a id="route-reorder-20261108"></a>
<a id="s2-2a-results-20261107"></a>
<a id="s2-1-results-20261030"></a>
<a id="value-copy-priority1-results"></a>

- [执行存储试验与否决](../.codex-sync/knowledge/bootstrap-performance/runs/2026-10-30-s2-1.md)、[值复制结果](../.codex-sync/knowledge/bootstrap-performance/runs/2026-10-29-value-snapshots.md)、[作用域复用与绑定槽](../.codex-sync/knowledge/bootstrap-performance/runs/2026-11-07-s2-2a.md)和[整体结构写时复制设计](../.codex-sync/knowledge/bootstrap-performance/designs/2026-11-08-v1-struct-cow-design.md)。旧执行存储顺序及其估算以历史方案留存，本轮决策使用 0.3 的两条路线。

<a id="p4-s12026-10-23windows另一台机器c04摘要轮次按被调用方优先访问"></a>

- [C04 被调用方优先 A/B](../.codex-sync/knowledge/bootstrap-performance/runs/2026-10-23-p4-s1-callee-first.md)。

<a id="windows完整ctest回归2026-10-22"></a>

- 2026-10-22 Windows CTest 逐项分析、旧 P／S 与 A–G 路线、过往 N1 实施细节见[整理前原文](../.codex-sync/knowledge/bootstrap-performance/originals/2026-11-18-VM与自举性能改造分析.md)。归档原文中的相对链接以原 `docs/` 路径为基准。
