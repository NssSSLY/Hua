# 2026-12-05 · 步骤 2.2 实施与验证记录（2.2a / 2.2b / 2.2c-1）

- **日期 / 平台**：2026-12-05，Windows x86-64（`tests/build/hua.exe`，`HUA_HOME=huaBin`）
- **基线**：`main@cd2fada`（2.1 `std.signal` / `HUAB 38`）+ 2.1 P1 修复
- **设计依据**：[2.2 三层渐进详细设计](../designs/2026-12-05-step2-2-replan-design.md)

## 1. 改动清单

1. **2.2a · `TaskRuntime` fail-fast 与 `taskgroup` 退出记录回收**（[src/tasks.cpp](../../../../src/tasks.cpp)、[tests/task_runtime_tests.cpp](../../../../tests/task_runtime_tests.cpp)）
   - `end_group_async` / `finish_async` 改为共享 `settle_children_async`：并发监听组内所有子任务，任一未观察子任务出错即刻广播取消全部兄弟任务并唤醒调度器，待全员清理完成后按创建顺序确定性归并输出并优先重抛根因错误（`!canceled_failure` 优先于级联 `E4101`）。
   - `end_group_async` 在 `[start, end)` 收尾后执行 `children.resize(start)`，释放已完成组记录；同时严格保留 `D002-c` 单作用域 4096 累计创建上限与 64 并发上限合同。
2. **2.2b · 纯 Hua 并发批处理与有界窗口模块 `std.conc`**（[std/conc.hua](../../../../std/conc.hua)、[src/module.cpp](../../../../src/module.cpp)、[selfhost/modules.hua](../../../../selfhost/modules.hua)、[selfhost/stdlib_manifest.json](../../../../selfhost/stdlib_manifest.json)、[tests/tools/sync_stdlib_contract.py](../../../../tests/tools/sync_stdlib_contract.py)）
   - 提供 `Range`、`max_workers`、`clamp_workers`、`partition_ranges`、`window_ranges`、`merge_ordered_ints`、`merge_ordered_strings`，结构化错误域 `domain = "conc"`，不升 `HUAB`（保持 `HUAB 38`）。
   - 已同步纯 Hua 源码与自举清单至 `huaBin/src/std/conc.hua`、`huaBin/src/compiler/` 与 `huaBin/manifest.json`（注：`huaBin/bin/hua.exe` 二进制及原生静态库尚未重打包）。
3. **2.2c-1 · `TryFastSync` 两段式可挂起快路径**（[include/hua/tasks.hpp](../../../../include/hua/tasks.hpp)、[include/hua/resume.hpp](../../../../include/hua/resume.hpp)、[src/tasks.cpp](../../../../src/tasks.cpp)、[src/signal_stdlib.cpp](../../../../src/signal_stdlib.cpp)、[src/vm.cpp](../../../../src/vm.cpp)、[src/native_rt.cpp](../../../../src/native_rt.cpp)）
   - 在 VM 与原生桥接进入 `invoke_resumable` / `NativeFiber` 前增加 `try_invoke_resumable_fast`（覆盖已就绪 `task_await`、`std.task.timeout`、已就绪/非阻塞 `std.signal.wait` 及非挂起内建），命中快路径时零协程帧、零 `Suspend`、零纤程切换。
4. **验证夹具与脚本**
   - [tests/fixtures/step2_2_case_a_batch.hua](../../../../tests/fixtures/step2_2_case_a_batch.hua)
   - [tests/fixtures/step2_2_case_b_backpressure.hua](../../../../tests/fixtures/step2_2_case_b_backpressure.hua)
   - [tests/fixtures/step2_2_case_c_failfast.hua](../../../../tests/fixtures/step2_2_case_c_failfast.hua)
   - [tests/step2_2_concurrency_tests.py](../../../../tests/step2_2_concurrency_tests.py)

## 2. 实测数据与验证结果（Windows x86-64）

| 验证项 | 路径 / 命令 | 结果与关键数据 |
|---|---|---|
| CTest 定向回归 | `ctest --test-dir tests/build -R 'task\|signal\|stdlib_contract'` | **6/6 通过**（`task_runtime` 0.96s、`signal_step2_1` 1.03s、`task_resume_single` 0.56s、`task_resume_migration` 0.30s、`task_resume_public` 4.91s、`stdlib_contract` 0.49s） |
| `native_rt.cpp` 语法检查 | `clang++ -std=c++20 -Iinclude -fsyntax-only src/native_rt.cpp` | **通过** |
| 用例 A（0/1/257/4097 保序批处理 + 4097 组回收） | `interpret` / `run` / 无源码 `HUAB 38` | **三路径通过**；`interpret` 4 分区加速 1.86×（126.0 ms → 67.8 ms）；VM 极小计算体呈明显任务派生阈值（串行 0.71 ms vs 4 分区 9.61 ms）；4097 次分批 `taskgroup` 全部回收无 `E4099` |
| 用例 B（1 MiB / 16 MiB 4 KiB 块背压 + 提前退出） | `interpret` / `run` / 无源码 `HUAB 38` | **三路径通过**；16× 放大输入后 `max_inflight_bytes` 稳定锁定在 `32768`（`W = 8` 块）；19 块提前退出立即停拉 |
| 用例 C（2000 ms 慢兄弟 + 立即 `E4004` + `defer` 清理） | `interpret` / `run` / 无源码 `HUAB 38` | **三路径通过**；总耗时 **61–78 ms**（远低于 2000 ms），确定性输出 `CLEANUP_EXECUTED` 且主错误稳定为 `E4004` |
| 2.2c-1 `TryFastSync`（10,000 次 `raise` + `signal.wait`） | `run`（VM） | **通过**；10,000 次就绪等待总耗时 **101.3 ms**（~10.1 µs/次，零协程帧分配） |
| 2.1 信号回归 | `python tests/signal_step2_1_tests.py tests/build/hua.exe` | **7/7 通过**（含 `interpret wait=-1` 真实 `SIGBREAK`） |

## 3. 2.2c-2（`std.channel`）门禁结论

- 基于 A/B/C 实测，有限批处理、有界拉取流和失败清理均已由现有 `taskgroup` + `std.conc` + `TryFastSync` 完整覆盖，当前**无须提前引入公开 `std.channel` 或升级 `HUAB 39`**。
- 保留 `2.2c-2` 为按需门禁：待 3.3（HTTP 连接池 / WebSocket 推送）或 3.4（SQL 连接池）出现明确推送队列证据时再基于 `TryFastSync` 启建。
- **剩余未验收项**：Linux 实机验证与 `huaBin/` 完整二进制重打包同步。
