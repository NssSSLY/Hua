# 2026-12-01 Step 0 + Step 1 验收：稳定 `List<int>` C ABI + 进程内轻量 `X64Emitter` 替换 Wasmtime

## 任务与改动
- **基线**：`main@ae89700`（Wasmtime 寄存器热循环层 + 已归档 `2026-12-01-inproc-x64-and-huac-cache-plan.md`）。
- **Step 0（稳定 C ABI 边界）**：
  - 新增 [include/hua/runtime_abi.hpp](../../../../include/hua/runtime_abi.hpp) 与 [src/runtime_abi.cpp](../../../../src/runtime_abi.cpp)（接入 `CMakeLists.txt`）：用 `static_assert(offsetof(...))` 锁死 48B `HuaListI64Header`（`data`/`len`/`cap`/`revision`/`owner`/`int_fast`/`writable`）与 40B `NativeVmCtx`（`regs`/`step_limit`/`steps_out`/`result_out`/`lists`），并提供 `extern "C" hua_rt_list_i64_grow` 慢路径。
- **Step 1（进程内 `X64Emitter` + W^X `CodeArena` 替换 Wasmtime + `List<int>` 热循环）**：
  - 新增零依赖 [src/x64_emitter.hpp](../../../../src/x64_emitter.hpp)：实现严格 W^X 4 KiB 分页 `CodeArena`（`RW → RX`，永不 `RWX`）与轻量 `X64Emitter`（覆盖 `mov`/`add`/`sub`/`imul`/`mul`/`cqo+idiv`/`div`/`and`/`or`/`xor`/`shl`/`sar`/`shr`/`neg`/`cmp`/`test`/`setcc`/`cmovcc`/`jcc`/`jo`/`jmp`/`call`/`ret` 与前向 `rel32` 回填）。
  - 重写 [src/register_native.hpp](../../../../src/register_native.hpp) 彻底移除 `<wasmtime.h>` 依赖：统一 Win64/SysV 单指针入口 `int (*)(NativeVmCtx*)`、频次贪心 10–11 GPR 分配、硬件 `jo` 溢出检查、编译期数学证明精确的 64 位无符号常量乘法逆元除法/取模、2× 展开计数循环，以及循环退出写回（`return_mode == false`）与部分提交去优化（`rc == 2`，保证 `List<int>` 写循环中途 `E4002` 时零重复副作用且诊断与步数 100% 精确）。
  - 扩展 [src/register_vm.cpp](../../../../src/register_vm.cpp)：支持单函数多段顺序热循环独立编译（`NativeLoopSlot`）、`VLoad` 列表句柄别名传播与 `R::ListLen`/`ListGetI`/`ListSetI`/`ListAppendI` 零装箱降级；热循环阈值由 `4096` 降至 `256`。

## 同机 A/B 实测（Windows 11 x64，Ryzen 7 9700X，Clang 23.1.2 `-O2 -static`）
每项 9 轮取末 5 轮中位数，所有校验值与 `--report-budget` 精确步数均与 `HUA_NO_NATIVE_LOOPS=1` 逐项一致（原始脚本与数据：`tests/artifacts/inproc-x64-step1-20261201/bench_step1.{py,json}`）：

| 负载 | C++ `-O2` | 原 Wasmtime (`4a6577f`) | **新 `X64Emitter` HUAB** | **新 `X64Emitter` 源码** | 对比 C++ `-O2` | 对比解释器 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `int_loop_5M`（500 万次整数位运算+取模） | 12.550 ms | 16.782 ms（首轮 18.43） | **12.374 ms**（首轮 12.61） | **12.727 ms** | **0.99× / 1.01×** | 5.2×（64.72 ms） |
| `point_mod_2M`（200 万次 4 字段结构体+调用） | 5.715 ms | 6.935 ms（首轮 10.32） | **6.024 ms**（首轮 7.55） | **5.966 ms** | **1.05× / 1.04×** | 51.2×（305.69 ms） |
| `list_vec_300k`（30 万项 `List<int>` 3 循环） | 2.277 ms | 15.607 ms（首轮 16.73） | **1.505 ms**（首轮 1.83） | **1.495 ms** | **0.66×（反超 1.52×）** | 11.8×（17.70 ms） |

## 语义、诊断与自举复核
- **寄存器 VM 差分（`python tests/register_vm_tests.py tests/build/hua.exe . tests/build`）**：**51/51 组通过**（新增 5 组 `List<int>` 专项：`native_loop_list_append_update_sum`、`native_loop_list_limit_exceeded` `E4009`、`native_loop_list_oob_deopt` `E4009`、`native_loop_list_late_overflow` 写循环中途 `E4002` 部分提交去优化、`native_loop_list_alias_guard` 同源别名保护；双入口核对精确步数）。
- **定向回归**：`plain_record_execution`（35 项）、`binary_collection_tests`（191 项）、`concurrency_tests`（69 用例 416 项）、`struct_cow_tests`（46 项）、`sync_stdlib_contract --check --self-test`（4/4）全过。
- **完整 16 模块 `C3` 自举核对**：`tests/build/hua.exe` 运行 `huaBin/lib/bootstrap/compiler.huab` 编译 `selfhost/archive_main.hua`，产出 `6,746,020` 字节、`100,911` 指令、`CRC32 3044214245`、SHA-256 `d1ccd905f5c5c39ccf283ddecaf8b7c6efa7f10daf90f7e5318bb8c4be63e1da`、`868,695,635` 步、`peak_calls 53`，与固定 `C2` 逐字节、逐指令步数完全一致。
- **`huaBin/` 同步**：已同步 `huaBin/bin/hua.exe`、`huaBin/lib/windows-x86_64/libhua_semantics.a`、`huaBin/include/hua/runtime_abi.hpp` 与 `huaBin/manifest.json`，并通过 `native_perf_batch1_tests.py --sdk huaBin`。
