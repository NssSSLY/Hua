# 2026-12-02 进程内 x86_64 发射器 Step 3 验收：方法级编译、`.pclntab` 与 `.huac` 持久化编译缓存

- **日期**：2026-12-02
- **基准提交**：`main@ae89700`（叠加本地未提交 Step 0 + Step 1 + Step 2 + Step 3）
- **环境**：Windows 11 x64，Ryzen 7 9700X，Clang 23.1.2（`.tools/llvm-mingw-20260922-ucrt-x86_64/bin/clang++.exe`），Ninja 1.13.2，Python 3.14.3

## 1. 实施改动

1. **稳定方法上下文与符号重定位 ABI**（[`include/hua/runtime_abi.hpp`](../../../../include/hua/runtime_abi.hpp)、[`src/runtime_abi.cpp`](../../../../src/runtime_abi.cpp)）
   - 冻结 96 字节 `MethodVmCtx`（含 `args`/`step_limit`/`steps_used`/`result_out`/`call_depth`/`call_limit`/`peak_calls`/`trap_code`/`trap_pc`/`trace_len`/`trace_cap`/`trace_pcs`/`output`/`rodata`）并以 `static_assert(offsetof(...))` 锁死；
   - 新增 `RuntimeSymbolId` 与 `extern "C"` 运行时帮手（`hua_rt_print_i64`/`hua_rt_print_bool`/`hua_rt_print_str`/`hua_rt_monotonic_ns`）及 `resolve_runtime_symbol()`。
2. **`X64Emitter` 重定位、直接调用与 `.pclntab`**（[`src/x64_emitter.hpp`](../../../../src/x64_emitter.hpp)）
   - 新增 `call_rel32(Label&)`、`mov_imm64_reloc(dst, symbol_id, addend)`、32 位访存指令、`Reloc`/`PcLnEntry` 记录器与 `CodeArena::publish_relocated()`（4 KiB 严格 W^X 分页，先写 `.text` 并 O(N) 回填 `.reloc` 64 位符号槽，再 `VirtualProtect(PAGE_EXECUTE_READ)` + `FlushInstructionCache`）。
3. **方法级/全模块 x86_64 编译器与 `.pclntab` 冷路径诊断**（[`include/hua/method_jit.hpp`](../../../../include/hua/method_jit.hpp)、[`src/method_jit.cpp`](../../../../src/method_jit.cpp)、[`src/register_vm.cpp`](../../../../src/register_vm.cpp)）
   - 编译闭合标量调用图（含递归/互调、算术/位运算/硬件 `jo` 溢出、地板除模、移位边界、整数 `range` 迭代、`print`/`time.monotonic_ns`/`abs`/`min`/`max`），`r15 = MethodVmCtx*`、`r14 = steps_used` 跨调用直传，基本块精确计步与精确 `call_depth`/`peak_calls` 维护；
   - 出错仅走冷路径写 `trap_code`/`trap_pc` 并沿调用栈写入 `trace_pcs[]`，由 `.pclntab`（按 `pc_offset` 排序二分查找）还原完整 `SourceSpan`（含字节偏移、源码高亮行）与 `called from` 调用栈；
   - 接入 `VirtualMachine::register_call`（有调用/无热循环函数走方法级编译；无调用单循环叶函数继续走 Step 1/2 的 2× 展开寄存器分配热循环）并暴露 `VirtualMachine::try_compile_native_module()`。
4. **`.huac` 持久化编译缓存与 `hua run` 冷启动快路径**（[`include/hua/huac.hpp`](../../../../include/hua/huac.hpp)、[`src/huac.cpp`](../../../../src/huac.cpp)、[`src/main.cpp`](../../../../src/main.cpp)）
   - 落地 64B 固定头 `HuacHeader`（`magic="HUAC"`, `version=1`, `flags`, `abi_hash`, `key_hash[32]`, `entry_offset`, `text_size`, `rodata_size`, `reloc_count`）+ `HuacAuxHeader` + 闭包清单（路径 + `size` + `mtime_ns` + `SHA-256`）+ `.text`/`.rodata`/`.reloc`/`.pclntab`/`.strings`；
   - **Tier 1（直接原生 `.huac`）**：命中时跳过前端词法/语法/语义/字节码与 VM 初始化，校验闭包后加载 `.text`、回填 `.reloc`、`VirtualProtect(RX)` 直接运行入口，支持 `--report-budget` 精确步数与 `.pclntab` 冷路径诊断；
   - **Tier 2（字节码 `.huac`）**：对含容器/复杂特性的多模块 `.hua` 输入缓存伴随 `.huac.huab`，命中时跳过前端解析、类型检查与字节码编译；
   - 支持 `HUA_CACHE_DIR` 自定义目录、`HUA_NO_HUAC=1` 关闭缓存、原子临时文件替换写入、损坏/截断文件安全回退自愈。

## 2. 实测性能结果

原始脚本与 JSON：[`tests/artifacts/inproc-x64-step3-20261202/bench_step3.py`](../../../../tests/artifacts/inproc-x64-step3-20261202/bench_step3.py)、[`results.json`](../../../../tests/artifacts/inproc-x64-step3-20261202/results.json)、[`multimod_coldstart.json`](../../../../tests/artifacts/inproc-x64-step3-20261202/multimod_coldstart.json)。

| 测试项 | 基线 / 关闭缓存（中位数） | Step 3 命中 / 启用（中位数） | 对照 C++ `-O2` EXE | 提速 / 结论 |
|---|---:|---:|---:|---|
| 10 模块 250 函数 `.hua` 冷启动 | `39.489 ms`（min `38.682`） | **`9.455 ms`**（min `9.261`） | `9.689 ms`（空 EXE 进程启动） | **`4.18×`**；扣除 OS 进程启动，进程内 `.huac` 校验+加载+执行 `< 1 ms` |
| 递归 `fib(32)`（705 万次调用，`compiler`） | `110.899 ms`（寄存器解释器） | `28.625 ms`（无缓存 MethodJit） / **`21.766 ms`**（`.huac` 命中） | `9.354 ms` | **`5.09×`**（扣除 ~9.7 ms 进程启动，纯计算 ~12.1 ms） |
| Tier 2 `map_small.hua` 冷启动 | `15.601 ms` | **`10.919 ms`** | `9.689 ms` | **`1.43×`**（跳过前端，距空 EXE 仅 `1.23 ms`） |
| 完整 16 模块 `C3` 自举（`compiler.huab`） | `83.932 s`（Step 2） / `118.21 s`（Step 1） | **`77.695 s`** | — | 较 Step 2 再降 **`7.4%`（-6.24 s）**，较 Step 1 累计 **`-34.3%`** |
| Step 2 三项预热内核回归复核 | `map_str_50k` `12.29 ms` / `map_int_100k` `12.34 ms` / `buf_str_100k` `7.94 ms` | `11.842 ms` / `12.669 ms` / `8.239 ms` | — | 零回退，三项步数全部 `EXACT` |

## 3. 正确性与回归验收

- **`.huac` 专项测试**（[`tests/huac_cache_tests.py`](../../../../tests/huac_cache_tests.py)）：**8/8 通过**（Tier 1 缓存命中与 `--report-budget` 精确步数、`overflow_trace` `.pclntab` 冷路径高亮+`called from` 逐字节一致、同长/变长源码修改失效、多模块导入失效、损坏 `.huac` 回退自愈、Tier 2 字节码缓存、`.huab` 输入 Tier 1 缓存、profile 隔离）。
- **寄存器 VM 差分**：`python tests/register_vm_tests.py tests/build/hua.exe . tests/build` — **55/55 全过**（含 `.pclntab` 多帧 `overflow_trace` 与移位 `E4005`）。
- **并发与 GC 回归**：`python tests/concurrency_tests.py tests/build/hua.exe tests/build` — **69 用例 / 416 检查全过**。
- **完整 16 模块 `C3` 自举**：产物 `6,746,020` 字节，SHA-256 `D1CCD905F5C5C39CCF283DDECAF8B7C6EFA7F10DAF90F7E5318BB8C4BE63E1DA`（与固定 `C2` 逐字节一致），精确步数 **`868,695,635`**，`peak_calls 53`，墙钟 **`77.695 s`**。
- **`huaBin/` 同步**：已同步 `hua.exe`、`libhua_semantics.a`、`libhua_frontend.a`、新增头文件与 `manifest.json`（97 项校验刷新）。
