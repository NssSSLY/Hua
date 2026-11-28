# 2026-11-28 对标 C++ `-O2` 性能改造第一批实施与同机实测验收

## 1. 环境与基线身份

- **机器与系统**：AMD Ryzen 7 9700X（8C/16T），Windows 11 x64（`10.0.26100.0`）
- **参照编译器**：Clang `23.1.2`（`-std=c++20 -O2 -DNDEBUG -static`，与 Hua `--release` 同源工具链）、Go `1.22.0`、Java `SE 26.0.2.1`（HotSpot C2）、CPython `3.14.3`、Lua `5.4.7`
- **起点基线**：2026-11-27 `const`/`@test`/`HUA-D010` 收尾后 `huaBin/`（`G1==G2` `abaa6424...`）

## 2. 第一批核心改动

1. **原位内联位运算/移位/整数幂 + 标量运行时扩面 + 标量调用栈深内联**：
   - `include/hua/native_scalar.hpp`、`src/native_scalar.cpp`、`include/hua/native_rt.hpp`：新增内联 `bit_and`、`bit_or`、`bit_xor`、`shl`（二补码移位回验溢出 `E4002`、越界 `E4005`）、`shr`（越界 `E4005`）、`ipow`（负指数 `E4005`、乘法溢出 `E4002`）；为 `floor_div` 与 `mod` 增加 `a >= 0 && b > 0` 无分支快径；将 `native_scalar` 的调用深度守卫 `enter_scalar`/`leave_scalar` 改为头文件内联（保留完整 `"called from"` 诊断栈）。
   - `selfhost/native_cpp.hua`：`integer_operator()` 接入上述全部算子并移除 `& | ^ << >>` 的 `hn::general_binary` 装箱回退；对至少一侧为无异常原子的纯表达式消除 GNU 语句表达式 `({...})` 包裹，恢复 Clang 值域推导（VRA）；`supports_scalar()` 放行 `& | ^ << >> **` 及复合赋值。
2. **`std.list` 100% 非回调内联化 + 64 位空趟跳过基数排序 + `std.bytes.{len,at}` + `unwrap` 窥孔融合**：
   - `selfhost/stdlib_manifest.json`、`tests/tools/sync_stdlib_contract.py`、`selfhost/native_cpp.hua`、`include/hua/native_rt.hpp`、`include/hua/detail/native_algorithms.hpp`：将 `std.list` 剩余 11 项（`reserve`、`insert`、`remove_at`、`index_of`、`contains`、`reverse`、`sort`、`swap`、`truncate`、`slice`、`dedup`）与 `std.bytes.{len,at}` 全部迁入内联类型化模板（`std.list` 23/23 函数清零 `bridged`）。
   - `hn::radix_sort_i64`：对 `N >= 256` 的 `List<int>` 实施翻转符号位（`^ (1ULL << 63)`）的 8-bit LSB 基数排序，自动通过 `diff` 掩码 `O(1)` 跳过全等字节趟；`List<float>` 保留 `std::isfinite` `E4003` 检查后直调 `std::sort`。
   - `emit_call()` 识别 `unwrap(list.get/append/set)` 与 `unwrap(bytes.at)`，直接发射 `hn::list_*_unwrap` / `hn::bytes_at_unwrap` 并对无副作用参数按 `const&` 直传局部变量句柄，消除 32B `Result<T, Str>` 构造与 `shared_ptr`/`Ref` 引用计数屏障（冷错误分支仍委托原 `unwrap` 保持 `E4009` 与栈追踪逐字一致）。
3. **未逃逸 POD 结构体去 `RecordStorage` 包装**：
   - `selfhost/native_cpp.hua`：静态收集需借用/定址的结构体集合 `e.pinned`（`enum-layout`、实现 `interface`、含 `mutating` 方法、`mut` 形参、`Assignment`/`Update` 左值成员链）；凡不在 `e.pinned` 中的纯值结构体直接生成无 `RecordStorage` 包装的扁平 C++ `struct`（纯标量字段结构体同步生成头文件 `inline capture_value/clone`），解锁 Win64 寄存器传参与 Clang SROA。

## 3. 代际不动点与回归验收

- `python tests/tools/build_step1_huabin.py --work-dir tests/artifacts/native-perf-batch1-20261128-final`：
  - `G1 == G2` PE SHA-256：`0353c36b3f00ae8881a27c18bb3d0a4f1ae8bcd7563615be32373b5b3984cd3b`（`G1 163.866s`，`G2 9.674s` 15/15 缓存命中）
  - `G1 == G2` C++ SHA-256：`1c8eb7640eb59068c9e5c55db6559473aaf77de0af59971c623341b15c050c5a`（`9.070s` / `8.982s`）
  - `A2` SHA-256：`f9fcb494f004a7480b797f8de9bf6c5be67834be99f18be5fca601e59faa5425`（`30.128s`）
  - `C2 == C3` HUAB SHA-256：`d1ccd905f5c5c39ccf283ddecaf8b7c6efa7f10daf90f7e5318bb8c4be63e1da`（`C2 9.635s == C3 98.459s`，`873,558,023` 步，`6,746,020` 字节）
- 回归套件全部通过：
  - `python tests/tools/sync_stdlib_contract.py --check --self-test`（含 SDK 同步校验与 4 项负向自检）
  - `python tests/native_perf_batch1_tests.py --sdk huaBin`（`11.02s`，覆盖位运算/移位/幂、`std.list` 全内联 + 基数排序边界、POD/Pinned 结构体四路径及 10 项运行时错误码对照）
  - `selfhost_const_test_attr_tests.py`（`5.59s`）、`selfhost_methods_interface_generics_tests.py`（`4.10s`）、`step5_direction_a_tests.py`（`3.68s`）全过。

## 4. 同机对标 C++ `-O2` 前后实测对比

### 4.1 预热稳态纯计算内核（中位数，ms）

| 负载 | 改造前 Hua 原生 | **改造后 Hua 原生** | **C++ (`-O2`)** | 改造提速比 | 对标 C++ 结论 |
|---|---:|---:|---:|---:|---|
| `02_int_loop`（500 万次位运算+整除循环） | 122.064 | **4.549** | 4.531 | **`26.8×`** | **`1.00×` 追平 C++**（相差 `0.018 ms`） |
| `09_sort_algo`（10 万整数排序） | 27.393 | **0.942** | 1.935 | **`29.1×`** | **反超 C++ `std::sort` `2.05×`** |
| `03_fib_rec`（递归 `fib(32)`） | 7.889 | **7.483** | 3.302 | `1.05×` | 含 128 层栈深追踪，端到端已快于 Go |
| `05_map_ops`（2 万键 / 20 万查询，待第二批） | 42.538 | **39.515** | 11.241 | `1.08×` | 归入第二批（SSO `Str` + 异构查找） |

### 4.2 端到端冷启动耗时与内存（中位数）

| 负载 | 改造前 Hua 原生 | **改造后 Hua 原生** | **C++ (`-O2 -static`)** | Go `1.22` | Java `26` | 关键变化 |
|---|---:|---:|---:|---:|---:|---|
| `01_empty` | 6.19 ms / 4.65 MiB | **6.18 ms / 4.66 MiB** | 5.76 ms / 4.80 MiB | 9.95 ms | 40.75 ms | 体积 `467 KiB`（小于 C++ `1.38 MiB`） |
| `02_int_loop` | 129.60 ms / 7.99 MiB | **12.11 ms / 4.68 MiB** | 11.24 ms / 4.80 MiB | 15.66 ms | 47.09 ms | **`10.7×` 提速**，体积 `2.13 MiB → 0.46 MiB` |
| `03_fib_rec` | 22.94 ms / 4.65 MiB | **13.48 ms / 4.66 MiB** | 10.24 ms / 4.80 MiB | 16.54 ms | 44.38 ms | **`1.70×` 提速**，反超 Go |
| `04_list_vec` | 18.97 ms / 11.69 MiB | **12.53 ms / 11.93 MiB** | 8.74 ms / 9.20 MiB | 14.52 ms | 46.11 ms | **`1.51×` 提速**，反超 Go |
| `07_struct_compute` | 18.10 ms / 8.01 MiB | **13.29 ms / 8.02 MiB** | 10.06 ms / 4.81 MiB | 11.76 ms | 51.33 ms | **`1.36×` 提速**（纯计算由 `~11.9ms → ~7.1ms`） |
| `08_file_io` | 27.28 ms / 11.50 MiB | **11.40 ms / 11.48 MiB** | 7.52 ms / 8.42 MiB | 11.82 ms | 50.45 ms | **`2.39×` 提速**，反超 Go |
| `09_sort_algo` | 35.20 ms / 27.29 MiB | **10.72 ms / 9.33 MiB** | 8.17 ms / 6.04 MiB | 16.52 ms | 53.73 ms | **`3.28×` 提速**，内存降 **`65.8%`**（`-18 MiB`） |
