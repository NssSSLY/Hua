# VM与自举性能改造分析

更新于 2026-12-13。本文维护当前双端性能基线、自举性能结论、测量验收合同与后续性能待办；历次逐轮试验、失败与撤回的完整原始记录归档于 [项目记忆索引](../.codex-sync/knowledge/bootstrap-performance/INDEX.md)。

<a id="0-当前进度"></a>
## 0. 当前基线与阶段结论

### 0.1 已落地核心性能能力

- **进程内轻量 x86_64 JIT（循环级 + 方法级 + 子调用）**：零 Wasmtime 依赖的 W^X `CodeArena` + `X64Emitter` 已替换原 Wasmtime JIT 路径，支持整数/浮点/位运算、固定布局 `PlainRecord` SROA、连续 `List<int>`、`FlatIntSlot`/`FlatStrSlot` 扁平 Map、`Buffer` 批量写入、闭合标量递归/子调用及 `.pclntab` 冷路径栈回溯；保留逐指令精确计步与 `1024` 默认调用深度。
- **原生 `--release` 后端优化**：`selfhost/native_cpp.hua` + `native_rt.hpp` 落地整型位运算/无分支整除/浮点转换直发、`std.list` 23/23 全内联与基数排序、24B SSO `Str`、小型纯值函数内联、N3 整次/按模块增量缓存与 Windows/Linux 便携发行。
- **自举编译器算法改造**：C04 能力分析引入 50-bit 内联短来源池 `selfhost/origin_pool.hua`、`UnitPlan`、按字段返回需求与 Kosaraju SCC 局部不动点求解，将整次编译步数由 ~12.6 亿压降至 ~8.63 亿（16 模块闭包，C04 阶段原生提速 `6.80×`、VM 提速 `4.58×`）。
- **网络热路径**：`src/tcp_socket.cpp` 统一开启 `TCP_NODELAY`，消除 Linux 40 ms Delayed ACK 尖峰。

- **宿主静态检查**　2026-12-13 在 Windows 对 `hua check selfhost/native_cpp.hua` 单次测得原版 173.50 秒、安装版 44.391 秒。按摘要依赖重访并将固定声明移出控制流快照，6 条警告逐字一致。此项只测宿主检查，不能据此推算 VM 或自举提速。[范围与复验](../.codex-sync/knowledge/bootstrap-performance/runs/2026-12-13-d002-native.md)

### 0.2 最新双端实测基线（`main@687320b`，`tests/tools/bench_cross_platform.py`）

Windows 11（16 核 / Clang 23.1.2 / `huaBin/bin/hua.exe`）与 Ubuntu Linux x86_64（8 核 / Clang 18.1.3 / 零 Wasmtime 便携 SDK）同口径实测（详见 [P3 验收记录](../.codex-sync/knowledge/bootstrap-performance/runs/2026-12-03-p3.md)）：

- **冷启动（中位数）**：
  - Windows：`hua run .hua` `11.217 ms` / `hua run .huab` `9.451 ms` / `C++ -O2` `4.500 ms`
  - Linux：`hua run .hua` `6.686 ms` / `hua run .huab` `5.520 ms` / `hua --release` ELF `4.962 ms` / `C++ -O2` `1.914 ms`
- **热身计算内核（13 轮取后 9 轮中位数，HUAB 对比同机 C++ `-O2`）**：

| Kernel | Win C++ `-O2` | Win HUAB（倍率） | Linux C++ `-O2` | Linux HUAB（倍率） |
|---|---:|---|---:|---|
| `int_loop_5M` | `10.527 ms` | `13.239 ms` (**1.26×**) | `13.450 ms` | `14.015 ms` (**1.04×**) |
| `point_mod_2M` | `6.203 ms` | `5.266 ms` (**0.85×**) | `6.706 ms` | `5.849 ms` (**0.87×**) |
| `list_vec_300k` | `1.163 ms` | `0.689 ms` (**0.59×**) | `2.475 ms` | `0.411 ms` (**0.17×**) |
| `map_int_100k` | `4.398 ms` | `4.550 ms` (**1.03×**) | `2.857 ms` | `8.426 ms` (**2.95×**，Src `3.858 ms` = `1.35×`) |
| `map_str_50k` | `7.606 ms` | `5.867 ms` (**0.77×**) | `6.776 ms` | `9.475 ms` (**1.40×**，Src `4.742 ms` = `0.70×`) |
| `buf_str_100k` | `2.663 ms` | `23.508 ms` (**8.83×**) | `4.542 ms` | `19.951 ms` (**4.39×**) |
| `fib_32` | `3.338 ms` | `11.896 ms` (**3.56×**，JIT `7.79×`) | `3.764 ms` | `12.773 ms` (**3.39×**，JIT `8.44×`) |

- **HTTP/1.1 并发回路（8 客户端 × 50 Keep-Alive = 400 reqs）**：
  - Linux：**`6,244.6 req/s`** | Wall `64.06 ms` | P50 `0.843 ms` | P95 `1.752 ms` | P99 `2.712 ms`
  - Windows：`779.7 req/s` | Wall `513.01 ms` | P50 `0.096 ms` | P95 `0.206 ms` | P99 `0.469 ms`
- **16 模块自举固定点（Windows P1 阶段基线）**：原生 `C2` `~17–35 s`、VM `C3` `~131–147 s`（`863,138,598` 步，`C2 == C3` 逐字节一致，远低于 `600 s` 墙钟上限）。

<a id="03-下一步"></a>
<a id="cpp-parity-batches-20261128"></a>
<a id="selfhost-performance-plan"></a>
## 1. 当前待办性能项（按投入产出排序）

1. **排查 Linux 下 `map_*` 的 `Src` 与 `HUAB` 约 2× 差异**：Ubuntu 上 `map_int_100k`（`3.858` vs `8.426 ms`）与 `map_str_50k`（`4.742` vs `9.475 ms`）出现 `.huab` 明显慢于源码，而 Windows 无此差异；优先核对 `.huab` 加载与扁平 Map 快路径命中条件。
2. **优化 `buf_str_100k` 批量字符串拆分**：当前双端仍为 `4.4×–8.8×` C++ `-O2`，主要耗时在 `strings.split` 批量分配切片字符串对象。
3. **自举与真实代码执行层覆盖（`HUA-D028`）**：实测自举编译器约 `99.1%` 步数仍在通用寄存器解释器中。若后续继续压缩自举 VM 墙钟，优先在 `register_vm.cpp` 采用 `[[clang::musttail]]` 尾调用分发、`TypeId` 整数驻留并扩大结构体字段/字符串/`Result`/`?` 与方法调用的快路径覆盖（不建议手写多平台汇编重写 VM，详见[可行性评估](../.codex-sync/knowledge/bootstrap-performance/designs/2026-11-27-step5-decoupling-and-asm-vm-analysis.md)）。
4. **完整运行时 `--release` 体积与分配器评估**：完整运行时应用 EXE 体积瘦身（`HUA-D021`）；Windows 堆分配器是否替换待用户以同输入净收益裁定（`HUA-D035`）。

## 2. 基准入口与验收合同

### 2.1 常用压测与剖析命令

```powershell
# 跨平台统一基准（Windows 与 Linux 通用）
python tests/tools/bench_cross_platform.py --hua huaBin/bin/hua.exe --cxx clang++

# 内置 CPU 热点剖析（输出 hua.profile.cpu.v1 JSON，关闭零开销）
hua run --profile-cpu program.hua

# 微基准与 A/B 对照
python perf/run_bench.py --hua tests/build/hua.exe
python perf/ab_bench.py --base tests/build-baseline/hua.exe --new tests/build/hua.exe --repeat 7
```

### 2.2 测量与放行规则

1. **真实负载优先**：完整 `selfhost/archive_main.hua` 与 `bench_cross_platform.py` 为决策基准；同机 A/B 交替运行并取中位数，不凭单次运行或单一微基准放行。
2. **语义与计步不变量**：新旧路径处理同一冻结输入须保持输出、错误码、报错行、预算计步、退出码与 HUAB 逐字节一致；`compiler` 预算为 `600 s` 墙钟、`1000 亿` 步、调用深度 `1024`。
3. **代际复验**：改动编译器或 VM 热路径后须核对 `C2 == C3` 逐字节不动点及无源码加载执行。

<a id="asm-vm-feasibility-20261127"></a>
<a id="9-基于真实负载剖析的优化路线2026-10-22"></a>
<a id="native-release-route-20261114"></a>
<a id="s2-1-results-20261030"></a>
<a id="value-copy-priority1-results"></a>
<a id="p4-s12026-10-23windows另一台机器c04摘要轮次按被调用方优先访问"></a>
<a id="windows完整ctest回归2026-10-22"></a>
## 3. 历史记录索引

- 全部逐轮实验、失败与撤回证据：[项目记忆索引](../.codex-sync/knowledge/bootstrap-performance/INDEX.md)
- 历史整理前完整原文：[2026-11-18 归档原文](../.codex-sync/knowledge/bootstrap-performance/originals/2026-11-18-VM与自举性能改造分析.md)
