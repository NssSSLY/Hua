# 2026-12-01 普通 run `PlainRecord` 固定布局结构体 + 整数 `range` + 纯直接调用热点验收

## 任务与范围
- **基线**：`main@b9b3fca`（普通 `run` 整数热循环稳态 `1.088×`/`1.102×`）。
- **目标**：扩展共享寄存器 VM 的原生热循环编译层（[src/register_native.hpp](../../../../src/register_native.hpp)、[src/register_vm.cpp](../../../../src/register_vm.cpp)），在不改动 HUAB 格式、不改动 `selfhost/`、保持 100% 精确计步与调用深度/溢出诊断语义的前提下，支持：
  1. **固定布局 `PlainRecord` 标量替换（SROA）**：全 `int`/`bool` 字段（最多 8 字段）的 `PlainRecord` 在循环入口校验 `PlainRecordLayout*` 并解包为扁平 `i64` Wasm 参数，循环内 `PlainMakeStruct`/`PlainInitField`/`PlainField`/`PlainBind`/`VMov`/`VLoad`/`VStore`/`VCheck` 全部标量寄存器化，零堆分配与零 `Value` 装箱。
  2. **整数 `for i in 0..n` 范围循环（`R::IterNext`）与动态循环上界**：在入口守卫 `step == 1 && done == 0` 且对动态上界 `limit_reg` 增加 `[1, 2^30]` 入口守卫，将 `IterNext` 降级为标准计数循环以复用 2× 展开、区间溢出消除与循环外统一计步。
  3. **小型无环纯直接调用内联（`R::Call`）**：支持最大 4 层非递归直接调用（单次 ≤ 64 指令，无回边，参数与返回值为 `int`/`bool` 或非 `mut` `PlainRecord`），按真实 VM 指令权重累加（含 `R::Call` 与 `Return`/`ReturnValue`）并维护 `min_call_headroom` 入口守卫与 `execution_metrics->call(...)` 峰值调用深度。
  4. **补齐标量指令集**：`Op::Neg`、`Op::Not`、`Op::Shl`、`Op::Shr`、`Op::Nop`（精确步权）、通用两非常量 `Op::Multiply` 溢出检查，以及放宽寄存器/指令上限至 `64` / `512`（`uint64_t` 活跃集位图）与前缀 `PlainRecord`/`RangeInit` 区间事实保留。

## 同机实测（Windows x64，Clang 23.1.2 `-O2 -static`）
200 万次迭代 4 字段 `Point` + `step(p, i)` + `for i in 0..2000000`（9 轮取末 5 轮中位数，输出值、精确步数与 `peak_calls` 均与 `HUA_NO_NATIVE_LOOPS=1` 逐项一致）：

| 负载 | C++ `-O2` | 源码 `hua run` 稳态 | HUAB `hua run` 稳态 | 关闭热循环 VM | 相对 C++ / 提速 |
| --- | ---: | ---: | ---: | ---: | --- |
| `point_mod_2M`（取模+按位） | 8.127 ms | **8.126 ms**（首轮 18.50） | **8.242 ms**（首轮 11.51） | 486.9 ms | **1.000× / 1.014×**（**59.1×**） |
| `point_mask_2M`（纯位掩码） | 0.946 ms | **1.520 ms**（首轮 5.21） | **1.526 ms**（首轮 5.22） | 456.1 ms | 1.607× / 1.613×（**298.9×**） |

## 语义、诊断与自举复核
- **寄存器 VM 差分（`python tests/register_vm_tests.py tests/build/hua.exe`）**：**46/46 组通过**（新增 5 组：`native_loop_point_range_and_call` 含 `bool` 字段与只读值复制快照、`native_loop_point_nested_calls` 2 层嵌套直接调用、`native_loop_point_late_overflow` 第 5000 次迭代迟发 `E4002` 与 `called from` 调用栈、`native_loop_point_budget_limit` 默认预算 `E4099`、`native_loop_point_call_depth_limit` 递归外层触顶 `E4099`；全部在 `.hua` 与 `.huab` 双入口核对精确 `steps`）。
- **定向 CTest**：`archives_extensions`、`plain_record_execution`、`module_contract`、`stdlib_contract` **4/4 通过**（`26.97s`）。
- **完整 16 模块 `C3` 自举核对**：新版宿主运行 `huaBin/lib/bootstrap/compiler.huab` 编译 `selfhost/archive_main.hua`，产出 `6,746,020` 字节、`100,911` 指令、`CRC32 3044214245`、SHA-256 `d1ccd905f5c5c39ccf283ddecaf8b7c6efa7f10daf90f7e5318bb8c4be63e1da`、`868,695,635` 步、`peak_calls 53`，与既有基线逐字节、逐指令步数完全一致。
- **`huaBin/` 同步与 SDK 回归**：已同步 `huaBin/bin/hua.exe`、`huaBin/lib/windows-x86_64/libhua_semantics.a` 与 `huaBin/manifest.json`；`python tests/native_perf_batch1_tests.py --sdk huaBin`（7 组四路径正例 + 16 组负例诊断）全过（`53.71s`）。
