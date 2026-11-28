# 2026-11-28 HUAB 寄存器列表融合、PlainRecord 标量传播、对齐修复与原生 `float(int)` 直发实测

## 背景与改动

基于 `2026-11-28` 连续整数列表存储（Step 2A）基线，执行四项定向优化与回归修复：

1. **消除 `run_registers` 对齐退化与 `ListData` / `binary_stdlib` 冗余**：
   - `CMakeLists.txt` 为 `src/register_vm.cpp` 增加 `-falign-functions=64 -falign-loops=32`（非 MSVC），消除 Zen 5 64B Op Cache 边界漂移导致的整数循环 `+6%` 回退。
   - `include/hua/value.hpp` 在 `ListData` 缓存 `const bool int_storage`，免去高频 `element_type == "int"` 字符串比较。
   - `src/binary_stdlib.cpp` 为 `List<int>` 的 `get`/`set`/`append`/`pop`/`snapshot` 补齐 `if constexpr (std::is_same_v<Item, I>)` 标量快径，免去冗余 `copy_value(read_only(...))` 与 `enforce_type(...)`（类型不匹配时回退原路径保持完整诊断）。
2. **寄存器 VM `list.get/set/append + unwrap` 与 `list.len` 标量融合（Step 2B）**：
   - `src/register_vm.cpp` 新增 `R::ListLen`、`R::ListGetI`、`R::ListSetI`、`R::ListAppendI` 与 `register_list_fallback` 冷回退路径；在翻译期识别未遮蔽的 `$std$list$get/set/append` 紧接 `unwrap`（以及 `$std$list$len`），并消除紧邻的局部变量 `R::VLoad` 句柄拷贝。
   - 运行时 O(1) 检查 `int_storage` / `writable` / 界限（含 `1,000,000` 容量上限），确认成功后递增 `revision` 并直接读写 `ints` 到标量寄存器；异常、只读或非整数列表无副作用回退标准 `invoke_builtin` + `unwrap`（保持 `E4007`/`E4009` 与 `SourceTrace`）。
3. **寄存器 VM `PlainRecord` 字段标量传播与直建快路径（Step 2C）**：
   - `src/register_vm.cpp` 在 `Entry` / `Local` 上传播 `const PlainRecordLayout*`（覆盖参数、`MakeStruct`、`Bind`、`Load`、函数返回值），新增 `R::PlainMakeStruct`、`R::PlainInitField`、`R::PlainBind`、`R::PlainField`。
   - 字段读取直出 `Kind::Int`/`Float`/`Bool` 标量寄存器使下游 `p.x + p.y` 命中 `R::AddI`/`ModI`；字段初始化直写 `cells[offset]` 免去装箱与 `enforce_type`；`PlainBind` 在临时源上直接移动免去 `shared_ptr` 引用计数抖动。非 `PlainRecord` 或物化后无损回退 `register_value_op`。
4. **原生后端 `float(int)` / `float(float)` 去桥接**：
   - `selfhost/native_cpp.hua` 在 `call()` 中对参数静态类型为 `int`/`float` 的 `float(x)` 直发 `static_cast<hn::F>(x)`（`float(string)` 仍走 `hn::call_builtin` 保持诊断与 `stdlib_manifest.json` 合同不变）。

## 同机三版本交替 A/B 实测（Windows 11 x64，Ryzen 7 9700X）

基准脚本：`tests/artifacts/huab-vm-opt-20261128/bench_ab.py`，原始数据：`tests/artifacts/huab-vm-opt-20261128/bench_ab_results.json`。HUAB 对比三版冻结 Release 宿主：`step2`（Step 2A 前）、`step2a`（Step 2A 后）、`after`（本轮 `huaBin/bin/hua.exe`）；每项 1 次预热 + 5 次随机交错独立进程，预热内核每进程 13 轮取后 9 轮中位数。

| 负载 | `step2` | `step2a` | 本轮 `after` | 对比 `step2a` | 对比 C++ `-O2` |
| --- | ---: | ---: | ---: | ---: | ---: |
| HUAB `w02_int_loop` 预热内核 | 75.829 ms | 80.079 ms | **68.224 ms** | **-14.8%**（反超 `step2` 10.0%） | 15.0× |
| HUAB `w04_list_vec` 预热内核 | 222.539 ms (59.10 MiB) | 214.622 ms (14.55 MiB) | **16.037 ms** (14.58 MiB) | **13.4× 提速 (-92.5%)** | 7.9×（原 106×） |
| HUAB `04_list_vec` 端到端 | 231.833 ms (58.30 MiB) | 225.839 ms (14.52 MiB) | **28.550 ms** (14.52 MiB) | **7.9× 提速 (-87.4%)** | — |
| HUAB `w07_struct_compute` 预热内核 | 226.264 ms | 222.382 ms | **90.891 ms** | **2.45× 提速 (-59.1%)** | 25.3×（原 62×） |
| HUAB `07_struct_compute` 端到端 | 238.632 ms | 238.097 ms | **103.870 ms** | **2.29× 提速 (-56.4%)** | — |
| 真实编译 `origin_pool.hua` (HUAB) | 1548.398 ms (29.94M 步) | 1523.849 ms (29.94M 步) | 1530.494 ms (29.91M 步) | 持平（SHA-256 逐字节一致） | — |
| 原生 `w10_float` 预热内核 | — | 216.58 ms（原基线） | **8.226 ms** | **26.3× 提速 (-96.2%)** | **1.02×**（C++ 8.10 ms） |
| 原生 `10_float` 端到端 | — | 230.93 ms（原基线） | **18.489 ms** | **12.5× 提速 (-92.0%)** | C++ 15.17 ms / Go 19.52 ms |

## 正确性与自举不动点验收

- **宿主定向回归**：`hua_plain_record_tests`（34 项）、`register_vm_tests.py`（37 程序差分）、`plain_record_execution_tests.py`（7 用例 35 项）、`binary_collection_tests.py`（191 项）、`struct_cow_tests.py`（46 项）、`concurrency_tests.py`（69 用例 416 项）、`collections_p0_tests.py`（33 项）、`deque_heap_tests.py`（32 项）、`callbacks_l01_tests.py`（57 项）全部通过。
- **16 模块自举与 `huaBin/` 重装配**：`build_step1_huabin.py --work-dir tests/artifacts/huab-vm-opt-20261128` 达成 `G1 == G2` C++ 不动点（`56152bac840b6329...`）与 `C2(9.02s) == C3(100.622s, 868,695,635 步)` HUAB 逐字节不动点（`d1ccd905f5c5c39c...`，`6,746,020` 字节）。
- **SDK 回归**：`sync_stdlib_contract.py --check --self-test`、`native_perf_batch1_tests.py --sdk huaBin`、`selfhost_const_test_attr_tests.py --sdk huaBin`、`selfhost_methods_interface_generics_tests.py --sdk huaBin`、`step5_direction_a_tests.py --sdk huaBin` 全过。
