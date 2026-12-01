# 2026-12-01 Step 2 验收：`HuaMapHeader` / `HuaStr` / `HuaBufHeader` 快路径与 `MapEntries` 扁平存储

## 任务与改动
- **基线**：Step 0 + Step 1（进程内 `X64Emitter` + `List<int>` 零装箱热循环）。
- **稳定 C ABI 扩展（[include/hua/runtime_abi.hpp](../../../../include/hua/runtime_abi.hpp)、[src/runtime_abi.cpp](../../../../src/runtime_abi.cpp)）**：
  - 冻结 24B SSO `HuaStr`、48B `HuaMapHeader`、32B `HuaBufHeader`，扩展 `NativeVmCtx` 至 64B（全部 `static_assert(offsetof(...))` 锁死）。
  - 实现 10 项零装箱 `extern "C"` 快路径帮手：`hua_rt_map_{put,get_or,has,get}_prefix_i64`（栈上 `std::to_chars` 拼接前缀+十进制整数零堆分配查询/插入）、`hua_rt_map_{put,get_or,has,get}_i64` 与 `hua_rt_buf_write_{str,int}`（保持 1,000,000 Map 上限与 128 MiB Buffer 上限）。
- **`MapEntries` 扁平开放寻址快径（[include/hua/map_entries.hpp](../../../../include/hua/map_entries.hpp)、[src/value.cpp](../../../../src/value.cpp)、[src/gc.cpp](../../../../src/gc.cpp)）**：
  - 为 `map[int]int` 新增 `FlatIntSlot`（24B 槽），为 `map[string]int` 新增 `FlatStrSlot`（22B 内联 SSO，零 `std::string` 堆分配），支持在首次写入即进入扁平态，遇 `begin()`/`erase()`/泛型访问时透明物化为原有序节点表；GC 对扁平标量 Map 直接跳过边扫描。
- **`X64Emitter` 与 `NativeLoopLowerer` 扩面（[src/register_native.hpp](../../../../src/register_native.hpp)、[src/register_vm.cpp](../../../../src/register_vm.cpp)）**：
  - 在 `X64Codegen` 中对含 `extern "C"` 帮手调用的循环自动切至 ABI callee-saved 寄存器池，接入上述 10 条 Map/Buffer 原生指令。
  - 在 `NativeLoopLowerer` 中支持符号串 `"prefix" + format_int(n, 10)` / `str(n)` 消除、`R::VCheckIndex`/`VLocateIndex`/`VStoreLocation`/`VIndex`+`unwrap`/`maps.get_or`/`has`/`buffer.write_{str,int}` 降级，支持最内层嵌套循环编译及 `return_mode = false` 自动回退。

## 同机 A/B 实测（Windows 11 x64，Clang 23.1.2 `-O2 -static`）
每项 9 轮取末 5 轮中位数，所有校验值与 `--report-budget` 精确步数均与 `HUA_NO_NATIVE_LOOPS=1` 逐项一致（脚本与原始数据：`tests/artifacts/inproc-x64-step2-20261201/bench_step2.{py,json}`）：

| 负载 | C++ `-O2` | Step 1 HUAB | **Step 2 HUAB** | **Step 2 源码** | 对比 C++ `-O2` / 提速 |
| --- | ---: | ---: | ---: | ---: | ---: |
| `map_str_50k`（5 万插入 + 10 万查） | 10.992 ms | 42.239 ms | **12.291 ms** | **13.357 ms** | **1.12× / 1.21× C++（3.44× 提速）** |
| `map_int_100k`（10 万插入 + 10 万查） | 5.141 ms | 43.201 ms | **12.343 ms** | **13.541 ms** | 2.40× C++（**3.50× 提速**） |
| `buf_str_100k`（10 万次 Buffer 写 + `split`） | 2.505 ms | 28.570 ms | **7.938 ms** | **8.026 ms** | **3.60× 提速**（其中 10 万次写循环 `24.0 → 1.77 ms`，`13.6×`） |

## 语义、诊断与自举复核
- **寄存器 VM 差分（`python tests/register_vm_tests.py tests/build/hua.exe . tests/build`）**：**55/55 组通过**（新增 4 组：`native_loop_map_string_keys`、`native_loop_map_int_keys`、`native_loop_map_missing_unwrap` `E4009`、`native_loop_buffer_write`；双入口核对精确步数）。
- **定向回归全过**：`plain_record_execution`（35 项）、`binary_collection_tests`（191 项）、`collections_p0_tests`（33 项）、`strings_p0_tests`（63 项）、`concurrency_tests`（69 用例 416 项）、`struct_cow_tests`（46 项）、`sync_stdlib_contract --check --self-test`（4/4）。
- **完整 16 模块 `C3` 自举核对**：墙钟由 Step 1 的 `118.209 s` 降至 **`83.932 s`（-29.0%）**，产出 `6,746,020` 字节、`100,911` 指令、`CRC32 3044214245`、SHA-256 `d1ccd905f5c5c39ccf283ddecaf8b7c6efa7f10daf90f7e5318bb8c4be63e1da`、`868,695,635` 步、`peak_calls 53`，与固定 `C2` 逐字节、逐指令步数完全一致。
- **`huaBin/` 同步**：已同步 `huaBin/bin/hua.exe`、`libhua_semantics.a`、`runtime_abi.hpp`、`map_entries.hpp` 与 `manifest.json`，并通过 `native_perf_batch1_tests.py --sdk huaBin`。
