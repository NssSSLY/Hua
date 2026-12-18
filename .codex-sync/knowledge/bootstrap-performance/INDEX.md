# Hua自举性能项目记忆索引

- [D024-D / D034 完整方案与复现](designs/2026-12-18-d024-d-d034.md)

- 2026-12-18 · [Windows 统一发行设计](designs/2026-12-18-windows-unified-sdk.md) · [构建、回归与实际交付](runs/2026-12-18-windows-unified-sdk.md)

- [2026-12-18 · main 与 master 合并检查](../../checkpoints/2026-12-18-main-master.md)

- 2026-12-07 [阶段 1（步骤 3.1 I/O & 文件系统 + 步骤 3.2 JSON 深化）双端验收](runs/2026-12-07-stage1-io-json.md)：完成 `std.stream.copy_n`/`std.fs.temp_dir`（HUAB 40）、纯 Hua `std.bufio`/`std.fsx`/`std.jsonx` 与 `hua gen json` 语义模型代码生成器（`Buffer` 直出较中间树提速 Win `1.42×` / Linux `1.63×`），Windows（6/6）与 Ubuntu Linux（12/12 + 便携 SDK 116 文件）全过。

- 2026-12-06 [步骤 2.3 网络底层基础（`std.ip` + `std.dns` HUAB 39）](runs/2026-12-06-step2-3-net.md)：新增纯 Hua `std/ip.hua` 与 C++ `std.dns`（4 原语、`TryFastSync` 字面量直通、独立有界 DNS 阻塞池、超时/取消），Windows 五路径、`huaBin/` 同步及 6/6 CTest 全过，Linux 待验。
- 2026-12-17 [D024-D 第四轮 build 分派与 HUAB、Linux 原生构建](runs/2026-12-17-d024-d-build.md)。

- 2026-12-17 [D024-D 第三轮 check 分派与源码、归档检查](runs/2026-12-17-d024-d-check.md)。

- 2026-12-17 [D024-D 第二轮 fmt 分派与格式化验收](runs/2026-12-17-d024-d-fmt.md)。

- 2026-12-17 [D024-D 纯 Hua CLI 首轮与 Linux 对照](runs/2026-12-17-d024-d-cli.md)。

- 2026-12-16 [D024-D `fmt` 与 `check` 纯 Hua CLI 迁移验收](runs/2026-12-16-zzz-d024-d-fmt-check.md)。

- 2026-12-16 [D024-D 四命令、可搬迁 SDK 与启动耗时](runs/2026-12-16-zz-d024-d-cli.md)。

- 2026-12-16 [Hua SDK 源码树收敛与现行待办整合方案](designs/2026-12-16-sdk-source-tree-and-roadmap-plan.md)。

- 2026-12-13 [D012 纯 Hua 路由、HTTP 回环与自举验证](runs/2026-12-13-zzzzzz-d012-router.md)。

- 2026-12-13 [D006/D016 结果组合、跨模块泛型与两条代际链](runs/2026-12-13-zzzzz-d006-d016.md)。

- 2026-12-13 [D024-C 并行内核、直接调用与完整六路径](runs/2026-12-13-zzzz-d024-c.md)。

- 2026-12-13 [D024-B2 局部结构、推断与直接调用实验](runs/2026-12-13-zzz-d024-b2.md)。

- 2026-12-13 [D024-B1 多目标赋值、清理与原生性能对照](runs/2026-12-13-zz-d024-b1.md)。

- 2026-12-13 [D024-A 六路径基线和 D034 首轮验收](runs/2026-12-13-z-d024-coverage.md)。

- 2026-12-13 [D047 原生布局与交接精简](runs/2026-12-13-d047-native.md)。

- 2026-12-13 [D002/D019 独占移交与归还、宿主检查提速](runs/2026-12-13-d002-native.md)。

- 2026-12-12 [D046 原生函数值与闭包验收](runs/2026-12-12-zzz-d046-native.md)。

- 2026-12-12 [P1 纯 Hua 泛型标准库与安装版验证](runs/2026-12-12-zz-p1-hua-stdlib.md)。

- 2026-12-12 [单向资源移交与函数值的宿主、自举和 SDK 验收](runs/2026-12-12-z-p0-ownership-functions.md)。

- 2026-12-12 [Task、标准库和 Windows SDK 审查实测](runs/2026-12-12-runtime-review.md)。

- 2026-12-04 [步骤 2.1 系统信号与优雅退出](runs/2026-12-04-step2-1-signal.md)。

- 2026-12-04 [步骤 1.6 基准、格式化和 SDK](runs/2026-12-04-step1-6-bench-fmt.md)。

- 2026-12-04 [步骤 1.5 TOML／INI、Windows SDK 和规模基准](runs/2026-12-04-step1-5-config.md)。

- 2026-12-04 [1.1—1.4 P0／P1／P2 修复、SDK 同步与验证](runs/2026-12-04-stdlib-audit-fixes.md)。

- 2026-12-04 [1.1—1.4 Windows 标准库复审](runs/2026-12-04-step1-1-to-1-4-audit.md)。

- 2026-12-04 [步骤 1.4 std.cli 实现、Windows 五路径和规模基准](runs/2026-12-04-step1-4-cli.md)。

- 2026-12-04 [CLI、TOML 与 INI 提案](designs/2026-12-04-cli-toml-ini.md) · [跨模块实现审查](runs/2026-12-04-cross-module-review.md)。

- 2026-12-03 [步骤 1.3 时间格式与时区](runs/2026-12-03-step1-3-time.md)。

- 2026-12-03 [P3 生态、调试剖析、包锁、C 嵌入 API 与两项 Linux 基准修复](runs/2026-12-03-p3.md)：完成 `TCP_NODELAY` 与 `MethodJit` 子调用加速（`fib(32)` `7.86×`）、`HUA_ENABLE_WASMTIME=OFF` 零 Wasmtime 构建（`HUA-D013`）、`--profile-cpu` 与 `hua debug` DAP（`HUA-D043`）、Linux 便携 SDK 打包脚本（`HUA-D042`）、`hua pkg lock/check` 依赖锁（`HUA-D032`）与纯 C11 `embed.h` 嵌入 API（`HUA-D014`），8/8 核心 CTest 与 `huaBin/` 103 项同步全过。

- 2026-12-03 [P2 诊断、match、Result、TCP/HTTP 与 Linux 验证](runs/2026-12-03-p2.md)。

- 2026-12-02 [P2 D007 诊断聚合](runs/2026-12-02-p2-d007-diagnostics.md)。

- 2026-12-02 [P1 收口与 `huaBin/` 同步](runs/2026-12-02-p1-integrated.md)：深调用 `1024`（`HUA-D041`）、`map[int]int` `1.168×` / Buffer `1.010×` 达标，`fork_values` 实测无净收益已撤回，`huaBin/` 达成 `C2 == C3` 不动点（`c1275b1d...`）并通过 66 项寄存器差分与 97 项清单校验。

- 2026-12-02 [HUA-D040 遗留修复与 P1 基线](runs/2026-12-02-d040-follow-up-p1.md)。

- 2026-12-02 [HUA-D040 预算与缓存修复](runs/2026-12-02-d040-jit-budget-and-cache.md)。

## 现状综合评估、Step 3 复核勘误与下一步方向（2026-12-02）

基于 `main@8d21ef9` 全面评估性能、安全、实用性、易用性与生态边界，实测发现并登记两个 P0 缺陷（`HUA-D040`：方法级 JIT 预算耗尽步数/位置偏移、`.huac` Tier 1 无密钥可伪造与缺版本键），修正 `C3` 单次测量归因与冷启动指标口径，明确 P1（真实代码覆盖、调用深度 `HUA-D041`、`map[int]int`/Buffer 补齐）、P2（Linux `HUA-D042`、TCP/HTTP 服务端、诊断语法）与 P3（`.pclntab` 调试剖析 `HUA-D043`）实施顺序。[完整评估](designs/2026-12-02-status-and-next-directions.md)

## Step 3：方法级 x86_64 编译、`.pclntab` 与 `.huac` 持久化编译缓存（2026-12-02）

冻结 96B `MethodVmCtx` 与重定位符号表，在 `X64Emitter` 补齐 `call_rel32`/`mov_imm64_reloc`/`PcLnEntry`/`publish_relocated`，实现方法级 x86_64 编译器（`method_jit.{hpp,cpp}`）与 64B 头 `.huac` 持久化编译缓存（`huac.{hpp,cpp}`，Tier 1 直接原生 + Tier 2 多模块字节码缓存）并接入 `hua run`。10 模块 250 函数 `.hua` 冷启动 `39.489 → 9.455 ms`（`4.18×`，进程内 `< 1 ms`），`fib(32)` `110.899 → 21.766 ms`（`5.09×`），完整 16 模块 `C3` 自举墙钟由 `83.932 s` 再降至 `77.695 s`（`-7.4%`，较 Step 1 累计 `-34.3%`，`d1ccd905...`，`868,695,635` 步）。`huac_cache_tests.py`（8/8）、`register_vm_tests.py`（55/55）、`concurrency_tests.py`（69/416）全过。[验收记录](runs/2026-12-02-inproc-x64-step3-huac-cache.md)

## Step 2：`HuaMapHeader` / `HuaStr` / `HuaBufHeader` 快路径与 `MapEntries` 扁平存储（2026-12-01）

冻结 24B SSO `HuaStr`、48B `HuaMapHeader`、32B `HuaBufHeader` 与 10 项零装箱 `extern "C"` 帮手，在 `MapEntries` 实现 `FlatIntSlot`/`FlatStrSlot`（透明物化 + GC 跳过），并在 `X64Emitter` 接入符号串消除、Map 读写与 Buffer 写入热循环。`map_str_50k` 达 `12.29 ms`（`1.12×` C++，`3.44×` 提速），`map_int_100k` `3.50×` 提速，`buf_str_100k` `3.60×` 提速（写入循环 `13.6×`），完整 16 模块 `C3` 自举墙钟由 `118.21 s` 降至 `83.93 s`（`-29.0%`）。55 组差分、7 项定向回归与 `huaBin` SDK 回归全过。[验收记录](runs/2026-12-01-inproc-x64-step2-map-str.md)

## Step 0 + Step 1：稳定 `List<int>` ABI 与进程内轻量 `X64Emitter` 替换 Wasmtime（2026-12-01）

冻结 48B `HuaListI64Header` / 40B `NativeVmCtx` 与 `hua_rt_list_i64_grow`，以零依赖严格 W^X `CodeArena` + `X64Emitter` 彻底替换 `register_native.hpp` 的 Wasmtime 路径并打通多段循环与 `List<int>` 零装箱热循环。同机预热对照 C++ `-O2`：`int_loop_5M` `0.99×/1.01×`、`point_mod_2M` `1.05×/1.04×`、`list_vec_300k` `1.50 ms`（`0.66×` C++，较 Wasmtime 提速 `10.4×`）。51 组差分、5 项定向回归、完整 16 模块 `C3`（`d1ccd905...`，`868,695,635` 步）及 `huaBin` SDK 回归全过。[验收记录](runs/2026-12-01-inproc-x64-step0-step1.md)

## 进程内轻量 x86_64 发射器、宿主容器稳定 ABI 与 `.huac` 持久化缓存方案（2026-12-01，设计稿）

规划 Step 0（冻结 `HuaListI64Header`/`HuaStr`/`HuaMapHeader` 稳定 C ABI 边界）→ Step 1（进程内 `X64Emitter` + `CodeArena` 替换 Wasmtime 并打通 `List<int>` 热循环）→ Step 2（`Map`/`Str` 稳态 ≤ 1.20× C++）→ Step 3（方法级/全模块 LIR + `.pclntab` + `.huac` 持久化缓存，并与脱离 C++ 阶段 2 合一）。[详细方案](designs/2026-12-01-inproc-x64-and-huac-cache-plan.md)

## 普通 run `PlainRecord` 固定布局结构体 + `range` + 直接调用热点（2026-12-01）

在共享寄存器 VM 原生热循环层实现全 `int`/`bool` `PlainRecord` SROA、`for i in 0..n`（`R::IterNext`）、动态上界守卫、最多 4 层纯直接调用内联与精确指令步权计步。200 万次迭代 `Point` 取模版源码 `8.126 ms`（`1.000×` C++）、HUAB `8.242 ms`（`1.014×`，`59.1×` 提速），位掩码版提速 `298.9×`；46 组寄存器 VM 差分、4 项定向 CTest、完整 16 模块 `C3`（`d1ccd905...`，`868,695,635` 步）及 `huaBin` SDK 回归全过。[验收记录](runs/2026-12-01-direct-run-plain-record-call-tier.md)

## 两个普通 run 入口的整数验收（2026-12-01）

标量热循环编译、精确预算和 C2/C3 对照。[验收记录](runs/2026-12-01-direct-run-integer-tier.md)

## C/C++ 1.20 倍实施与验收（2026-12-01）

原生内联与列表入口检查、发布缓存紧凑摘要、HUAB AOT 完整入口实验、C 字符串补测与自举复核。[验收记录](runs/2026-12-01-c-1p2-implementation.md)

## C/C++ 1.20 倍目标前置排查（2026-12-01）

同机五项对照、Point 内联与 List 检查归因、原生缓存延迟、HUAB 输入验证边界。[排查记录](runs/2026-12-01-c-1p2-audit.md)

## 原生字符串和 VM 七步优化（2026-12-01）

原生 Map 预热 10.20 → 3.96 ms，拼接拆分 14.71 → 8.33 ms。 包含完整自举归因、常量除法撤回和 VM 架构判断。[实测记录](runs/2026-12-01-native-and-vm-seven-steps.md)

## 原生 format_int 类型化直调（2026-11-30）

Map 预热 36.57 → 10.25 ms，拼接拆分预热 30.28 → 15.03 ms。保留进制、整数极值与诊断语义。[实测记录](runs/2026-11-30-native-format-int.md)

## HUAB 寄存器列表融合、PlainRecord 标量传播、对齐修复与原生 `float(int)` 直发（2026-11-28）

消除 `run_registers` 对齐回退（`w02_int_loop` `80.08 → 68.22 ms`，`-14.8%`），落地寄存器 VM `list.* + unwrap` 融合（`w04_list_vec` `214.62 → 16.04 ms`，`13.4×`）、`PlainRecord` 字段标量传播与直建快径（`w07_struct_compute` `222.38 → 90.89 ms`，`2.45×`）及原生 `float(int)` 直发（`w10_float` `216.58 → 8.23 ms`，`26.3×`，追平 C++ `8.10 ms`）。重建 `huaBin/` 达成 16 模块 `G1 == G2` 与 `C2 == C3` 逐字节不动点（`d1ccd905...`），9 项 VM 回归与 5 项 SDK 回归全过。[实测记录](runs/2026-11-28-huab-vm-list-struct-native-float.md)

## HUAB 整数列表连续存储（2026-11-28）

30 万项整数列表峰值工作集 58.34 → 14.55 MiB，预热 223.47 → 212.67 ms。含任务快照、回调和原生桥回归及 C2/C3 核对。[实测记录](runs/2026-11-28-huab-int-list-storage.md)

## HUAB 位运算与结构体直建（2026-11-28）

寄存器整数位运算、两个 VM 的标量记录直建，含逐项诊断计数、同输入 A/B、A07 回归及两次完整自举字节核对。[实测记录](runs/2026-11-28-huab-register-bitwise-plain-record.md)

## Hua、C++、Go、Java 同机复测（2026-11-28）

记录 11 项端到端、9 项预热、四档并行度、构建和内存，以及同算法排序和浮点转换对照。[实测记录](runs/2026-11-28-cross-language-current.md)

## 对标 C++ `-O2` 性能攻坚第一批验收与第二、三批任务级方案（2026-11-28）

完成第一批原生性能改造：原位内联整型 `& | ^ << >> **` 与非负 `floor_div`/`mod` + 标量栈深头文件内联、`std.list` 23/23 全内联（含 64 位空趟跳过基数排序）+ `std.bytes.{len,at}` + `unwrap` 窥孔融合、未逃逸 POD 结构体去 `RecordStorage` 包装。Ryzen 7 9700X 同机对标 C++ `-O2`：预热 `02_int_loop` `122.06 → 4.55 ms`（`26.8×`，`1.00×` C++ `4.53 ms`，体积 `0.46 MiB`），预热 `09_sort_algo` `27.39 → 0.94 ms`（`29.1×`，反超 C++ `std::sort` `1.94 ms` 达 `2.05×`，内存 `-65.8%`），`08_file_io`/`03_fib_rec`/`04_list_vec`/`07_struct_compute` 全面反超 Go 并逼近 C++。重装配 `huaBin/` 达成 `G1 == G2`（`0353c36b...`）与 `C2(9.64s) == C3(98.46s)` 不动点（`d1ccd905...`）。第二批（`hn::Str` 24B SSO + `Map` 异构直连）与第三批（VM 零装箱数据面 + Copy-and-Patch 基线 JIT）任务级方案已落盘（约定每批完成后移除活文档待办描述）。[第一批实测记录](runs/2026-11-28-native-perf-batch1-vs-cpp.md) · [第二、三批任务级方案](designs/2026-11-28-cpp-parity-batch2-batch3-plan.md)

## `selfhost/` 编译期 `const` 折叠、`@test`/属性与 `HUA-D010` 警告清零（2026-11-27）

在 `selfhost/` 完整补齐编译期 `const` 折叠（含溢出 `E4002`、除零 `E4004`、负整数幂/移位越界 `E4005`、非常量 `E3007` 对齐）、全部 6 项语言属性与 `@test` 语义检查，并在 `selfhost/native_cpp.hua` 为无通配符穷尽枚举/`bool` `match` 追加 `[[noreturn]] hn::fail` 终止路径，实现 13.3 MiB 完整自举生成器 `g2-self.cpp` 在 Clang `-Wreturn-type -Werror=return-type` 下 0 警告通过（关闭 `HUA-D010` 警告项）。重装配 `huaBin/` 达成 16 模块 `G1 == G2` PE/C++（`abaa6424...` / `ffbccc3a...`）与 `C2(9.42s) == C3(93.12s, 873,558,023 步)` HUAB 逐字节不动点（`d1ccd905...`，`6,746,020` 字节）；`selfhost_const_test_attr_tests.py`（`5.18s`）、`selfhost_methods_interface_generics_tests.py`（`3.72s`）与 `step5_direction_a_tests.py`（`3.38s`）全过。[验收记录](runs/2026-11-27-selfhost-const-test-d010.md)

## 方向 B1/B2/B3：`selfhost/` 固有方法、`interface` 与显式用户泛型全四路径（2026-11-27）

在不升级 HUAB 格式（保持 `HUAB format 33`）前提下，于 `selfhost/` 完整补齐 B1 固有方法（隐式 `self` + 传递 `mutating` 不动点）、B2 结构化 `interface`（含 `--release` `hn::Interface<Tag>` 动态派发、`mut` 借用与 `clone`）及 B3 显式用户泛型（`pending_gt` `>>` 拆合 + 新增 `selfhost/generics.hua` AST 单态化）。重装配 `huaBin/` 达成 16 模块 `G1 == G2`（`d9dafe29...`）与 `C2(19.94s) == C3(158.69s, 848,906,965 步)` 逐字节不动点（`669d061e...`）；`selfhost_methods_interface_generics_tests.py`（`10.51s`）、`step5_direction_a_tests.py`（`7.56s`）及 3 项契约 CTest 全过。[验收记录](runs/2026-11-27-selfhost-methods-interface-generics.md)

## 方向 A 收官：32 内建模块 / 422 内建函数 100% 四路径全通（2026-11-27）

完成 A1（`--release` 原生 `async/spawn/await/taskgroup` + 9 项 `std.task` 纤程挂起）、A2（19 项高阶回调标准库，自举类型检查 + `--release` 零装箱 C++20 模板直连）与 A3（`std.simd` 4 项自举解析放开）。重装配 `huaBin/` 达成 `C2(16.54s) == C3(125.47s, 794,922,023 步)` 不动点（`58cc4035...`）；`step5_direction_a_tests.py --sdk huaBin`（`7.44s` 全 4 路径）及 3 项契约 CTest 全过。[验收记录](runs/2026-11-27-direction-a-422-stdlib-100pct.md)

## 第 5 步第二波：零依赖流式 GZIP（`std.compress`）、5D 非回调标准库清零与 `packages/python/`（2026-11-27）

完成零三方 DLL RFC 1951/1952 `std.compress`（4 函数，`HUAB format 33`）、5D 非回调多态/句柄标准库双端打通（`random`/`deque`/`heap`/`maps`/`sets`/`list`/`alg`，含原生 `List`/`Map` `sync_from_value` 回写，自举 `401/422`）及 `packages/python/` `hua.package.v1` 封装。重装配 `huaBin/` 达成 `G1 == G2`（`f616fe8e...`）与 `C2(19.87s) == C3(175.47s, 784,461,934 步)` 不动点（`36c7d6b3...`）；Wave 2（`15.09s`）、Wave 1（`41.19s`）全 4 路径及 3 项契约 CTest 全过。[验收记录](runs/2026-11-27-step5-wave2-compress-5d-python.md)

## 第 5 步第一波：纯 Hua `std.csv`、线性时间 `std.regex` 与流式子进程 `std.process.start`（2026-11-27）

完成第 5 步第一波三项能力并统一升级 `HUAB format 32`：纯 Hua SDK 模块 `std.csv`（`std/csv.hua`）、线性时间 ReDoS 免疫 Thompson NFA `std.regex`（6 函数）与流式子进程 `std.process.start/stdin/stdout/stderr/wait/kill`（6 函数，Job Object + Handle List 隔离，`clone -> E3008`）。重装配 `huaBin/` 达成 `G1 == G2`（`903837f6...`）与 `C2(19.39s) == C3(160.01s, 756,482,587 步)` 不动点（`c898b9e0...`）；全 4 路径验收（含 CSV+Regex→SQLite 干净目录 EXE）与 `archives_extensions`/`module_contract`/`stdlib_contract` CTest 全过。[验收记录](runs/2026-11-27-step5-wave1-csv-regex-process.md)

## 第 5 步规划、脱钩 C++ 路线、`huaBin` 定位与汇编重写 VM 评估（2026-11-27）

记录第 5 步 5A–5E 详细切片、全仓 C++（25,616 行）vs Hua（11,300 行）组件归属盘点、三阶段脱离 C++ 依赖路线、`huaBin` 活体种子库定位与纯化标尺，以及汇编重写 VM 的收益/难点/跨平台（Linux/iOS）分析与 `[[clang::musttail]]` + `TypeId` 替代方案。[深度分析](designs/2026-11-27-step5-decoupling-and-asm-vm-analysis.md)

## 应用路线第 4 步：`std.stream`、`std.url`/`std.http`（HTTPS/WinHTTP）与纯 Hua `std.sse`（2026-11-27）

完成统一流式 `std.stream`（14 函数，`Reader`/`Writer`）、`std.url`（4 函数）、平台无关 `HttpBackend` + Windows 零三方 DLL `WinHttpBackend`（`std.http` 14 函数，支持严格 TLS/`ca_cert_pem`、跨源重定向剥离凭证头、`body_too_large`、超时与 `WinHttpCloseHandle`/`HANDLE_CLOSING` 真取消）、`HUAB format 31` 及纯 Hua SDK 标准源码模块 `std.sse`（`std/sse.hua`）。重装配 `huaBin/` 达成 `G1 == G2`（`a978266e...`）与 `C2(17.34s) == C3(135.65s, 752,467,173 步)` 逐字节不动点（`74ae55d6...`）；4A+4B+4C（HTTPS/SSE 随机拆包→SQLite Agent 闭环）全 4 路径含干净目录 EXE、三路径异步取消/超时、`E3008` 负例与 `stdlib_contract` CTest 全过。[验收记录](runs/2026-11-27-step4-stream-http-sse.md)

## 应用路线第 3 步：Native ABI v2、随包 DLL 分发与 SQLite 原生扩展包（2026-11-26）

完成同步 Native ABI v2（`include/hua/native.h`、`NativeHandle` 宿主代次控制块与 LIFO 清理、`Bytes` 借用/复制、结构化 `Result<T, std.error.Value>`）、零 `wasmtime` `NativeExternalHost`、`hua.package.json` `native_libs`、`HUAB format 30 / native_abi 2`、Windows `--release` 便携目录分发（含 N3 缓存命中恢复伴随 DLL）及首个扩展包 `packages/sqlite/`；同步补齐 `docs/语言百科与设计核对.md` 全部 61 项现有诊断码。重装配 `huaBin/` 达成 `G1 == G2`（`e17f22f9...`）与 `C2(15.80s) == C3(124.83s, 743,192,893 步)` 逐字节不动点（`c23f98c8...`）；SQLite 四路径（含干净目录实跑、含 `\0`/非 UTF-8 `BLOB`、事务回滚、幂等关闭与 `E7001`）与 ABI v2 6 项负向诊断全过。[验收记录](runs/2026-11-26-step3-sqlite-extension.md)

## 应用路线第 2 步：单一权威标准库合同与 103 项纯表项双端打通（2026-11-26）

落地单一权威清单 `selfhost/stdlib_manifest.json` + `tests/tools/sync_stdlib_contract.py`（两级分桶生成与 `stdlib_contract` CTest 防漏门禁），打通 8 模块 103 项纯表项（`SH 206→297/374`、`--release 185→288/374`、`18/27` 内建模块四路径全通，B 类纯表项清零）。[详细方案](designs/2026-11-26-step2-stdlib-contract-plan.md) · [验收记录](runs/2026-11-26-step2-stdlib-contract.md)

## 应用路线第 1 步：仓库外多包 CLI、本地路径包解析与首批标准库双端打通（2026-11-26）

完成 374 项内建标准函数[逐接口覆盖表](designs/2026-11-25-stdlib-coverage-matrix.md)（自举 `134 → 206`、`--release` 原生 `61 → 185`）；在宿主与自举双端实现 `hua.package.json`（`hua.package.v1`）本地路径依赖、`@pkg/<name>/...` 逻辑源码标识、冲突/保留名/循环诊断与 N3 外部包缓存失效，开放二元 `Result<T, E>` 自定义/结构化错误注解并修复原生空切片字面量边界。重建 `huaBin` 通过 `G1 == G2` 与 `C2(14.76s) == C3(111.64s, 728,213,138 步)` 逐字节不动点，仓库外三包 CLI 五路输出/跨包错误位置/退出码、36 项诊断对照及 4 套 SDK 回归全过。[交付记录](runs/2026-11-26-step1-multi-package-cli.md)

## P0 收尾：C04 白盒单测适配、第二台实体机复现与 huaBin 重装配（2026-11-25）

第二台 Windows x64 实体机接手 `main@60dcb67`：恢复 3 项 C04 白盒单测（9 项相关 CTest 100% 通过）；重建含 `origin_pool.hua` 的 15 模块原生生成器（`17.45 MiB`，生成耗时 `30.16s → 6.41s`）与归档编译器（`16.97 MiB`），达成 `G1 == G2` PE/C++ 不动点及 `C2(6.62s) == C3(61.86s, 682,337,327 步)` 跨实体机逐字节复现（`566b7a698e394c9f...`）；更新 `huaBin/` 并通过 4 套仓库外 SDK 验收（候选编译器冷重建 `113.68s`）。[验收记录](runs/2026-11-25-p0-c04-tests-and-huabin.md)

## C04 分解式短 ID 来源池、操作表与 SCC 求解（2026-11-24）

冻结 14 模块自身输入实测：普通无埋点原生整次编译 `52.256s → 16.822s`（`3.11×`，峰值 `175.38 → 128.22 MiB`），VM 整次编译 `266.516s → 130.835s`（`2.04×`，步数 `1,260.05M → 624.77M` = `2.02×`），独立分阶段 C04 墙钟原生 `62.608s → 9.210s`（`6.80×`）、VM `336.173s → 73.469s`（`4.58×`），C04 步数 `934.62M → ~299.34M`（`3.12×`）。A07/C04 差分 `206/206`（`3,670` 检查）四路径全过，更新后 15 模块 `selfhost/` 达成 `C2 == C3` 逐字节固定点。含 Iter 1 及被否决 Iter 2 完整记录。[实测与验收](runs/2026-11-24-c04-incremental-dataflow.md)

## Windows 本地运行（2026-11-24）

源码 VM、原生直跑和独立 EXE 的本机对照。[记录](runs/2026-11-24-local-run.md)

## Windows N3.5（2026-11-24）

Windows 小程序冷构建、发行体积、搬移 PCH 和原始 PE 验收。[实测](runs/2026-11-24-n3-5-windows-release.md)

## Windows N3.4（2026-11-23）

完整原生生成器首次编译 13 个对象，用时 385.679 秒。仅修改词法器实现后重编 `lexer.hua` 一个对象，用时 70.031 秒。修改实际 `Token` 布局并由 Parser 读取新字段时只重编 Lexer 和 Parser。[记录](runs/2026-11-23-n3-module-objects.md)



## Windows N3.3（2026-11-23）

[整次发布缓存、失效验收与完整生成器规模实测](runs/2026-11-23-n3-native-cache.md)

## Windows N3.1／N3.2（2026-11-23）

[原生发行、仓库外搬移与 Hua 候选编译器验收](runs/2026-11-23-n3-native-sdk.md)


## Windows N4.2D 至 N4.4（2026-11-21）

[完整入口、归档一致性和代际验收](runs/2026-11-21-n4-full-entries.md)。

## Windows N4.2B／N4.2C 原生词法器（2026-11-21）

[容器、Result、四路径差分与切片测量](runs/2026-11-21-n4-lexer.md)。

## Windows N4.2A 结构体、字符串与模块初始化（2026-11-20）

[C3 归档及三路径差分](runs/2026-11-20-n4-records.md)。

## Windows N4.0／N4.1 首阶段（2026-11-20）

[种子、差分、生成规则变更和真实依赖盘点](runs/2026-11-20-n4-scalar.md)。

## Windows N2 整体验收（2026-11-20）

[复验、性能和代际产物](runs/2026-11-20-n2-final.md)。

## Hua 自举普通局部闭包（2026-11-20）

[同源差分、无源码归档和自举检查](runs/2026-11-20-n2-selfhost-closure.md)。

## Windows N2 快照、完成投递及载荷（2026-11-20）

[本机验收与对照](runs/2026-11-20-n2-followup.md)。

## Windows N2 Task 收拢优化（2026-11-20）

[实现、运行身份与 A/B](runs/2026-11-20-n2-task-join.md)。大结果收拢的 Windows 原生端到端耗时下降 49.6%，HUAB 下降 35.1%。

## Windows N2 Task 控制、多 worker 与 IOCP（2026-11-18）

[本机回归、对照和自举验收](runs/2026-11-18-n2-windows-workers-iocp.md)。

## 本机 SDK 移植与 N2.3 容器快照（2026-11-18）

[装配、代际与三路径差分](runs/2026-11-18-n2-container-tasks.md)。

## P0 完整阶段测量与源码标准模块

[完整自举 VM／原生阶段对照](runs/2026-11-18-full-selfhost-phase-profile.md) · [Windows SDK 源码标准模块](runs/2026-11-18-sdk-source-stdlib.md)

## Hua 自举编译器标量异步（2026-11-18）

[旧种子升级、两代产物和预算](runs/2026-11-18-selfhost-scalar-async.md)。

## Windows 可搬移种子 SDK（2026-11-18）

[搬移、产物与预算验收](runs/2026-11-18-windows-seed-sdk.md)。包内 C2、C3 逐字节一致。

## N2.1–N2.2 Windows 单计算线程原生 Task（2026-11-18）

[实施与实际核对](runs/2026-11-18-n2-single-worker.md)。

## Windows 跨语言基准（2026-11-18）

[端到端、工作集、预热及构建记录](runs/2026-11-18-cross-language-benchmarks.md)。Hua VM、HUAB 和原生与 Lua、Python、Java、Go、C++ 同机七任务对照，AST 递归达到 60 秒即停止。

## 当前性能路线（2026-11-18）

- [原生发布 N2–N5](../../../docs/VM与自举性能改造分析.md#native-release-route-20261114)与[完整自举提速计划](../../../docs/VM与自举性能改造分析.md#selfhost-performance-plan)。
- [N1 Windows 验收](runs/2026-11-18-n1-windows-acceptance.md)记录原生和 VM 的同源产物、计时与动态操作验收。
- [整理前原文](originals/2026-11-18-VM与自举性能改造分析.md)按字节保留旧性能文档。以下标题中的阶段及“当前”均对应各自日期。

## 当前主线：N1 本地后端（2026-11-17）

- [本地覆盖实施与验收](runs/2026-11-17-n1-native-coverage.md)
- [精确数值、固定数组和接口的同步语言覆盖](runs/2026-11-17-n1-sync-language.md)
- [复杂捕获、函数值和字段及容器写目标](runs/2026-11-17-n1-lifetimes-and-places.md)
- [高阶参数、动态复合值、绑定方法和 File 捕获](runs/2026-11-17-n1-dynamic-arguments.md)
- [短命闭包与带类型间接调用](runs/2026-11-17-n1-short-closures-and-calls.md)

## 当前交付：P1整数/双曲24接口（2026-11-04，11-05收尾）

[实际结果](runs/2026-11-04-p1-math-arithmetic.md)、[机器证据](runs/2026-11-04-p1-math-arithmetic.json)、[已定稿合同](designs/2026-11-04-p1-math-arithmetic-proposal.md)。since22，26模块332函数；21项定向回归与三路径/原生边界通过。边界加法/双曲组合对手写约1.50/1.54倍；纯循环首轮差异一次定向复核未复现，全部结果保留。下一项文本/编码基础提案；下方Set/位工具是上一批交付。


## 当前主线：HUA-D038 P1 Set/位工具（2026-11-04）

[已实现结果](runs/2026-11-04-p1-set-bit-tools.md)与[机器证据](runs/2026-11-04-p1-set-bit-tools.json)。6接口since21、26模块308函数，功能验收通过；Set/位工具手写对照约7倍/32.7倍。07_strings源模式约6%性能保留，详细诊断保留。下一项checked整数/双曲函数提案。[提案与原始基线](designs/2026-11-04-p1-set-bit-tools-proposal.md)。


## 当前最新：C07正式闭环完成（2026-10-30）

2026-10-30：当前 main@776d5f8 的 C07 正式自身闭环已验收。14模块/291088字节，210.844秒、1281255218步、peak_calls 52，C2 4195418字节、CRC32 3424058752；独立reader、编译器源码移除、生成行为和示例源码移走执行均通过。本轮未改生产源码/预算，未重跑C08或全量CTest，未提交推送。 [记录](runs/2026-10-30-c07-acceptance.md)；[机读证据](runs/2026-10-30-c07-acceptance.json)。以下“当前最新”均为历史轮次当时标题。

## 最新：S2-1试验未放行（2026-10-30）

[完整过程与否决](runs/2026-10-30-s2-1.md)。16字节候选退化，176字节位置池候选最终ast_pool七轮均略慢，默认接入撤回；独立实验测试与便携补丁保留。65项定向回归通过，未跑完整自举；A07/C04及恢复默认的最终确认见过程记录。下一步S2-2先细化标量类型槽能真正绕开的成本，不按sizeof预估收益。

## 最新交接方案（2026-10-29，未实施）

[第二优先执行存储方案](../../../docs/VM与自举性能改造分析.md#execution-storage-priority2)：S2-1轻量栈/稳定位置池开始，随后类型槽、帧/逃逸环境、Value瘦身。用户要求记录并推送；本轮无代码或性能测试。源码基线9a29cc6，第一优先证据仍见下方记录。

## 当前最新：值复制第一优先（2026-10-29）

[过程与结果](runs/2026-10-29-value-snapshots.md)。长字符串、叶记录字段体、不可变Result载荷共享；独占成员保留move。63项回归与完整A07/C04通过。结构体约1.13x，真实编译1.04x/0.99x，尚无显著自举提速；失败候选和超时均保留。


## 当前最新：CPython对齐·分发循环瘦身（2026-10-23，另一台Windows机器）

[记录](runs/2026-10-23-dispatch-slim.md)。四项单独A/B：只有LocalRef去owner保留（01 1.09x、02 1.04x）；pump_pending缓存0.87x、步数上限提前读取、帧缓存指令首址均撤回。C2仍为f73869fa…。

## 上一项：CPython对齐·调用路径（2026-10-23，另一台Windows机器）

[记录](runs/2026-10-23-calls-path.md)。帧缓存被调函数布局、调用点span改为指针：03_calls A/B 1.15x，其余0.99–1.03x，步数与HUAB不变，C2仍为f73869fa…；实参移动（D）无收益已撤回。

## 上一项：P4-S1 C04摘要轮次按被调用方优先访问（2026-10-23，另一台Windows机器）

[记录](runs/2026-10-23-p4-s1-callee-first.md)。同机同输入A/B：15.70→12.76亿步（-18.7%）、228.6→184.3秒，产物逐字节相同；P4-S1源码完整自举C2 207.8秒、C3 202.8秒、12.81亿步，C2=C3（4,195,418字节、CRC32 3424058752）。旧基线67faab1上的逐函数体诊断、来源流、超5亿测量、已撤回候选A与S2接口提案在分支bo11-capability-diagnostics-20261023。

## 上一项：D2 GC机制＋F1结构相等，同时段自举470→344秒（2026-10-22）

GC计数：一次自举4,381次回收、4.44亿次存活对象访问、GC 157/585秒（计数构建）。D2只改机制（HeapVisitor函数引用、回收工作区复用），同一C1 470.1→434.8秒、产物不变。F1 `==`结构相等，C04比较改用a==b，步数1.735B→1.570B，343.5秒，新旧C1同产物，C2=C3。Lua参照：Hua慢2.5–27倍。72项CTest全过。详见docs/VM与自举性能改造分析.md第0.2节。

## 上一项：第9节A/B阶段完成（2026-10-22）

A：内部计数、探针--mix、perf/count_bench.py、CPython参照（Hua慢4.3–10.4倍）。B：6项语义不变修改，微基准1.02–1.32x、分配/步下降，指令直方图与3a完全相同（融合按两步计），完整自举产物/步数不变，同时段约-2%（520→508秒）。C04阶段剖析显示GC 24.5%、copy 30%、内建31.5%（json_encode 7.6%），分发仅约3%，故下一步改为D2 GC与F1聚合相等。详见docs/VM与自举性能改造分析.md第0.2节。

## 上一项：真实负载计数与A–G优化路线（2026-10-22）

完整自举计数（scratch测量补丁，原始数据与补丁在tests/artifacts/perf-mix-20261022/，未进仓库源码）：18.3亿次堆分配=每条指令1.06次（372.8GB）；Load 28.4%（26%读字符串，9,308万次长字符串即分配；22.7%复制128字节Callable）；内建8,156万次（has 30%、unwrap 18%、len 10%、split 8%）；struct复制4,716万次；Value 144B、Instruction 336B、ValueLocation 400B。据此写出docs/VM与自举性能改造分析.md第9节A–G路线（目标成熟解释器量级，含各阶段预期与验收门槛）。

## 上一项：步骤3a VM热路径，自举474.3秒（2026-10-22）

Windows剖析（tests/tools/native_profile/）后做四项语义不变修改，详见docs/VM与自举性能改造分析.md第0.2节“步骤3a”。微基准1.07–1.19x（perf/results/win-step3a.json对win-step2.json，后者已用步骤3前二进制重测），完整自举555.6→474.3秒，步数1,735,764,055与产物sha256 55ec7f09…9881不变；72项此前通过的CTest全过。试过的“调用参数移入copy_value”无收益、struct_pass变慢，已撤回。剩余最大单项是Windows堆分配。

## 上一项：C04误报修复，首次完整自举并到达代际不动点（2026-10-21/22）

[修复、验证与结果](runs/2026-10-21-c04-false-positives-selfhost.md)。Windows本机tests/build（含Linux上完成的VM步骤1/2），compiler配置1000亿步/600秒。三处C04误报（744/1033/666，均与C++检查器规则不一致）已修；capability_c04 139例A07四路通过。完整自举555.6秒/1,735,764,055步生成4,182,995字节HUAB（CRC32 1559818211），gen2逐字节相同。余量约7%；全量CTest、Windows微基准、C09/G3未做。性能工作日志在docs/VM与自举性能改造分析.md第0节（2026-10-22用户确认保留为docs第10份活文档，只记每步结论；完整过程仍在本目录）。

## 当前最新：默认源码直接自举与失败归因（2026-10-20）

[总结、失败位置和证据边界](runs/2026-10-20-direct-selfhost-trace.md)；[机读摘要](runs/2026-10-20-direct-selfhost-trace-evidence.json)。默认14模块288120字节、种子e3f8a429、运行库3afa32e1；实际进入编译器main一次，165.063秒/500000001步，C04未完，无HUAB，未重跑。C04占总步72.21%；301次后续函数体访问占C04工作81.70%，同一体单次成本显著扩大。当前优先捕获真实调用摘要/写效果差量，再选传播单位改造；物化独占仅占总步1.31%，实验宿主准备不是当前默认失败原因。只做诊断，无性能源改动；工具初始化错误和小例校准分别保留。下方“最新”标题为各历史阶段当时状态，不代表当前方案。


## 最新：C04-R1/R2首轮试验，撤回默认（2026-10-20）

正确性190例/1000检查及私有合同通过，快照/合并集合缩小，但真实Parser/Modules步骤+0.76%/+1.06%，物化增加；当前候选自身162.687秒先到500M步、无HUAB，未重试。Value内嵌147项投影改为短ID91项仍未通过总体性能。候选保留tests/experimental/c04-r1-r2，默认selfhost按本轮开始原字节恢复；测试准备复用/阶段监督保留。**R1/R2性能目标未完成，跨函数精确版本失效尚未实现。** [完整原因、失败与下一方案](runs/2026-10-20-c04-r1-r2.md)。

更新：2026-10-20。供后续开发检索；不作为用户过程文档展开内容。

## 当前入口与过程归属（2026-10-20）

用户要求整合当前状态与方案，逐轮过程只在.codex-sync。当前进度见[项目概览](../../../docs/项目概览与进度.md)，唯一实施方案见[设计文档C04-R1/R2](../../../docs/设计决策与未决事项.md#bootstrap-recovery-plan)；原docs性能过程、设计/概览/百科及上下文完整原文见[整合归档](../planning/2026-10-20-consolidation/README.md)。以下runs/历史原件保留当时身份与路径语境，不把旧“下一步”当当前排程；新实验在runs追加。

当前3afa32e1/e3f8a429已实际直接自举一次，165秒先达500M步骤，无产物；不是文档推断。默认C04重访和单次传递工作扩大是当前证据，具体变化通道待捕获。方案以活设计文档为准，历史候选的“下一步”不自动覆盖；本轮没有性能实现改动或全量回归。

## 路径迁移（2026-10-20）

原build及6个build-*整体在tests/artifacts下保留同名；原tools/audit_*与native_cpu_sampler.cpp在tests/tools。历史runs/快照/日志的绝对路径不回填，按[迁移表](../../../tests/目录迁移表.json)定位。新的普通构建是tests/build/hua.exe（922fdab4），本轮未测性能；C04已测冻结运行时3afa32e1在tests/artifacts/build-bo11-body-20261019-r3/hua.exe，C0 e3f8a429在tests/artifacts/build/c04-call-20261020/compiler-after.huab。重新配置构建不能复用旧Ninja/CMake缓存。目录调整不算自举放行或性能改善。

## 最新：C04调用/合并/依赖工作削减（2026-10-20）

调用内owner/site复用、合并计数与每体依赖登记已验；Parser/Modules步骤-0.94%/-1.03%，C04阶段-3.60%，190例完整报告及三个HUAB对照通过。路径4717→857、依赖登记1993→914；摘要元素数量与函数体访问次数不变。宽样例峰值+0.74MiB保留；总体瓶颈未解决，本轮自身/代际0次。当前3afa32e1/e3f8a429，14模块288120字节。[详细工作量、证明与剩余事项](runs/2026-10-20-c04-call-work.md)。

## 最新：C04固定参数来源复用（2026-10-19）

参数完整默认来源表在同一分析图中精确复用，最多4096键/4096投影条目。真实Parser默认展开7433→2947（-60.35%），C04步骤-0.80%、整链-0.21%；产物/回执相同。184例四路/旧组件完整报告、最终184例无源码复核和17项缓存合同通过。惰性方案步骤+6.48%已撤回；冷宽State仍多6.81MiB且无提速。摘要实例化没有减少，P0继续该路径；本轮自身/代际0次，原500M失败仍有效。当前3afa32e1/7e476cb4，14模块285982字节。[详细证据](runs/2026-10-19-c04-parameter-origins.md)。

## 最新：统一运行时实施与验收（2026-10-19）

UR-1/2/3已接入并通过所选回归；最终3afa32e1/C0 32d46a34/14模块284756字节。Parser普通CPU32.969→26.578秒、产物/步数相同；约91%激活复用，结束受管存活0。唯一完整自身以e855c4b5运行，在143.859秒达到500M步，C04/instantiate_view失败无产物；最终缓存修正未再跑完整自身，C07自身/C08未验收。下一项P0为来源/摘要传播实际工作减少，预算与A07保持。缓存修正CPU相对首版反升7.86%也已记录，不以计数当提速。

[详细实施与验收](runs/2026-10-19-unified-runtime-implementation.md)；[唯一权威运行时设计](../../../docs/运行时与扩展设计.md#unified-value-frame-gc-plan)。下方旧身份只代表历史阶段。

## 最新：完整自身600秒实测（2026-10-19）

当前14模块284756字节、运行时80bad489/C0 32d46a34，完整自身仅运行1次，600.110秒达到600秒监督上限后终止；CPU 549.422秒、峰值工作集530.22MiB，无HUAB/回执，未重跑。完整栈143样本中86个（60.14%）经过GC；其中40个由值复制分配、18个由函数/循环环境分配触发。采样不是完整CPU计时，末步/阶段未知。生产代码/归档/原预算保持。 下一项优先值存储/环境寿命与全堆循环回收结构整改，再核对前端算法。[完整报告](runs/2026-10-19-formal-selfhost-600s.md)。旧模型精度/400秒余量不再是当前永久前置；原生产合同保持。

## 最新：逐目标函数体成本（2026-10-19）

已补齐三个真实输入的逐目标函数体工作量：534项核对、202次函数体访问通过；6次VM执行同回执/HUAB/步骤，0 VM失败/超时。既有观察证明21项和工具3项通过。当前14模块284756字节、普通80bad489、C0 32d46a34，旧278498/0ba558dc/047c0ecb交接不是当前身份，旧全矩阵不作本轮验证。准备阶段4失败/3超时已保留并定位，原生C0以阶段诊断162.375秒完成。生产代码/语言/预算保持，完整自身与代际0次。 下一项先解释match_statement中invoke30→54及摘要实例化增长的调用路径，再对照静态宽度候选选窄修复或模型修订。17个共同函数逐次步骤相同，但该目标单次步骤增长2.374倍；Parser观察CPU低13.38%，普通时间仍待校准。新留出、BO-G4/A11/C07自身/C08仍待；另保留诊断监督的后代管道收尾工具待办。 [详细记录](runs/2026-10-19-capability-body-cost.md)。

## 入口与维护约定

- 当前文档分工：进度只在docs/项目概览与进度.md，方案只在docs/设计决策与未决事项.md，性能步骤结论日志在docs/VM与自举性能改造分析.md（2026-10-22起）；完整过程只在本项目记忆。旧[步骤、影响与修复结果原文](../planning/2026-10-20-consolidation/originals/docs/自举性能排查与优化过程.md)原样保留，已不在docs持续维护。
- 历史原文：[2026-10-18重排前完整内容](archive/2026-10-18-自举性能排查与优化过程-重排前原文.md)。1664行，原字节保存；其中相对链接按原docs目录解释，不改写归档。旧建议与过期的“下一步”不代表新授权。
- 既有BO编号与16个显式锚点保留。新顺序以当前过程表为准；A/C/HUA-D编号、语言确认与验收状态不重排。
- 每次修复先登记具体假设、预计消除的工作、身份和停止条件；主文档只追加日期/任务/改动/同输入数据/正确性与结论。详细分析另存本目录runs/下的新文件，原始命令及JSON留在独立build证据目录，不复制会话或凭据。
- 失败和无提速结论必须保留；新版本的不同目的可测，未变化的成功负载不反复重跑。只有用户明确请求才提交/推送。

## 最新：BO-11重新放行判断（2026-10-18）

本轮复评完成，仍不放行正式自身：新基线4个真实训练规模及新7模块留出各一次普通/观察，共10次缩小VM执行；完整自身0、代际0。留出普通47.998秒/181524288步，总步骤预测-7.59%，能力阶段步骤-27.57%、观察墙钟-54.26%，超25%；Modules观察CPU扰动-11.49%，普通阶段时间未校准。失败模型完整场景不能作为实测或可靠界；调用深度余量尚未证明。

生产代码、普通0ba558dc、C0 047c0ecb及14模块278498字节保持。五组回执/HUAB逐字节相同、步骤与峰值调用相同、reader通过；8项新数值检查和16项既有放行检查通过。同身份复用上一轮32CTest、C04及布局/验证器/传输回归，本轮不冒称重新全测。首次玩具零目标检查零除已在负载前修复，原日志保留；无负载失败/超时。生产500M/128/GC65536/600秒/16MiB保持，未提交推送。

下一步先测逐目标函数体实际VM步骤和单次访问成本，再核对8层真实类型投影与来源/别名/snapshot规模；目前只确认大函数重访及平均成本随案例组成变化，未证明具体投影热点、二次复杂度或全局轮数。单独解决普通时间观察扰动；有新证据/改动后换新留出重建模型，禁止对本次留出调参再当独立验收。HUA-D028仍条件保留，A11/BO-G4/G5/C07自身/C08仍待。

[详细依据](runs/2026-10-18-bo11-readmission.md)；本机build/bo11-readmission-20261018/{summary,holdout-evaluation,semantic-work-analysis,final-audit}.json。下面旧快照只代表对应历史轮次，不覆盖本次交接。

## 此前：步骤3固定字段布局验收（2026-10-18）

普通结构体共享字段名、独立连续槽与跨实例字段索引已验收；类型ID、完整ShapeId/PathId未采用。Parser普通CPU29.156→23.391秒、Modules41.188→32.891秒，峰值分别减少43.89、61.73MiB；单次近时旧新控制，不外推整体自举或相乘历史收益。复制量/步骤保持，字段未命中-83.59%。[完整依据与工具失败](runs/2026-10-18-record-layout.md)。

当前普通0ba558dc2d190d6e3d1ad8bce8fb6d229fe82506686acbaf5bae890f9bccc0ae；C0 047c0ecb及14模块278498字节保持。profile probe aa3e5815、memory probe054989b7。3144布局检查、32既有CTest、C04 184/2851、验证器56/672、传输63通过；旧语法120秒超时经准备合并后34.4秒通过，保持上限。原始build/bo-step3-value-20261018/summary.json与final-audit.json。

下一项BO-11新放行模型；先冻结留出预测并验证阶段误差和时间/步骤余量。HUA-D028条件保留；A11/C07自身/C08仍未放行。下方身份为对应旧轮次，不能取代当前普通运行时；私有StructData72→104后旧独立原生探针不能冒充新布局。

## 此前：验证器前置验收（2026-10-18）

过程步骤2已验收，下一项步骤3成本复评。参数直传及只读全局查询消除逐代码块函数表扫描/全局名复制，保留初始化器重名与首错；56例/840检查、8例完整报告/独立执行、传输63检查通过。[详细依据](runs/2026-10-18-verifier-metadata.md)。

普通Parser CPU29.125→28.688秒、Modules41.016→40.266秒；单次顺序控制，峰值分别+0.77/+0.20MiB。331函数内核步骤-65.21%，不可替代整体1.50%/1.83%的CPU观察。新C0 `047c0ecb2327e3da565eab91a0dd91639a6eed9c8f79846fa0cfd484d1ccbd22`、14模块278498字节，仅bytecode_verify.hua变化；普通2019b42f不变。证据build/bo11-verifier-20261018/summary.json、ordinary-pairs.json、final-audit.json。下方均为此前已冻结切片；当前未放行A11/C07自身/C08。

## 此前：能力分析续项（2026-10-18）

步骤1所选修复与BO-05–07取舍已验收，下一项为验证器metadata重复函数表扫描。详细证据：[能力元数据/子树投影](runs/2026-10-18-capability-flow.md)。Parser CPU28.406→27.422秒、Modules40.203→38.500秒；仅本机单次近时控制。成员链State缓存已实测否决，不重提；BO-07保留JSON精确快路径。C04 184/2851、185次完整来源/标记/位置/work/passes差分、162项隔离通过。

当前最终C0 `13a2d83568a1caa32c9279e55ad7c2d34e8f472cea9d427594f59969abf39a9f`，14模块278031字节；普通2019b42f不变。build/bo08-flow-20261018/summary.json、final-pairs.json、final-audit.json。下面原有BO-10/11身份与结果为此前冻结证据，不作当前C0的性能预测。A11/C07自身/C08仍未放行。

## 当前路线与界限

1. 能力分析的实际工作量与一次窄修复已完成当前所选范围；后续若再改须登记新原因。已有dirty/dependents、shape、版本/alias缓存不能作为新设计重提。用函数重访、字段复制、路径/来源宽度和比较字节区分原因，不能由AST节点×函数数直接断言复杂度。
2. bytecode_verify.hua metadata重复扫描已消除，使用参数直传与只读全局表；当前331函数参照消除109892记录访问，整体收益仍小。不得再把此项作为未完成提案。
3. 步骤3已选用并验收普通结构体固定字段布局及跨实例字段索引，复制次数与步骤保持；TypeId/完整ShapeId未选。现有AST池、NodeId、move、局部槽位及这次布局不能再次宣称初次实现。
4. 若算法/表示改进后VM仍主导，评审HUA-D028的类型化执行或原生后端，复用HIR/MIR并说明缺口；不是本轮已授权批量实现或首次自举强制前置。
5. 用户已要求并实际进行一次600秒完整自身，超时无产物；下一项结构整改，模型只作参考。有新机制和正确性/真实负载证据后再一次C07，随后C08；不以BO-11诊断完成冒充自举完成。

## 固定合同与实验纪律

- 生产合同保持：500000000 VM步骤、128调用、GC65536、正式单次600秒、16777216字节报告。报告上限不等于HUAB文件上限。此前“不限时测试”授权已存在，无需反复询问，但不改变生产限制或授权盲跑。
- 此前内部预测25%/400秒条件保留作历史模型评估，不作为用户已授权实际自举的永久前置；实际产物与原生产合同决定验收。诊断时间仍需标明扰动，AST深度不能冒充VM调用深度。
- 正确性保留值隔离、共享容器规则、readonly/mut、Result与Error、求值/返回/defer/首错顺序、File/Task根及失败清理、HUAB/ABI。A07保持8层、32轮与未知保守回退；改调度前单独核对有限域、回退和首错。
- 同输入前后与“当前完整自身”分别保存；冻结源码闭包、C0/运行时SHA、构建选项和机器状态。普通墙钟/CPU、诊断时间、内核操作数、累计分配、live申请及RSS分别解释；不同轮次改善不相加/相乘，嵌套计时不直接相加。
- GC原生提速不会自动减少相同Hua算法的VM步骤；不靠放宽预算、改计数或挪用C++完整编译链冒充Hua自身成功。
- 一次正式失败后保留日志，回到新的原因/改动；不原样再跑600秒。规范化只处理已明确允许的字段，不宽泛删除stats、来源或错误差异。

## 此前BO-10/11身份与证据（最新身份见页首，执行前复核）

- Git基线main @ 5af2f631a4eadd20b02674685f5eff2d34adc439，BO-08–11脏工作区保留。未经请求不pull/stash/reset/提交/推送。
- 普通build/hua.exe：2019b42fd01b197233d679d69cbddead27466e13d8e354be36fe30a3eabc61da；Windows x64 Release Bridge OFF，INTERNAL_PROFILE OFF，GC_COST_PROFILE OFF。
- C0：fde452f68f71db444f2d3fd97778d3e27c4fff11ffe71e87dabb4c99f59bef05；14用户模块277220字节，48756 AST节点/272源码函数；331可执行函数/60347指令来自原生结构参照，不代表完整Hua编译已成功。
- 细分probe779706c6、memory probe6bd29e11；memory C0 b1ac18db只给副本增加阶段标记。原始完整SHA与14份源码在build/bo11-scale-20261018-r1/manifest.json及summary.json。
- 普通真实输入：type_rules 1.250630秒/6647126步/70.87MiB；ast_pool 7.159447秒/35337181步/166.10MiB；Parser 43.955602秒/137565825步/341.18MiB；Modules 47.131560秒/171343854步/414.51MiB。
- BO-11：节点/指令公式对Parser能力步骤低估78.41%；首版具体数值整理在取得Parser后，属事后迁移检查。修正模型在新Modules运行前已冻结，能力步骤高估44.45%，未过25%；两个模型均不可作为放行依据。
- 被否决模型的9.754亿步、诊断282.579秒及规划余量471.189秒不是实测、概率区间或可靠界。memory观测相对普通扰动15.92%–42.95%，不能统一比例换算。
- BO-11本机build/bo11-scale-20261018-r1：manifest.json、prediction-before-modules.json、prediction-evaluation.json、summary.json、final-audit.json；33监督命令171.191秒、16工具检查通过，3次不同目的VM、0完整自身/代际。1次纯审计schema前置停止已留档，无负载失败/超时。
- BO-10本机build/bo10-complete-20261018：summary.json、final-audit.json与memory/events；30项CTest及C04 174例2686检查是历史同身份结果，不冒充本轮新测。

## 历史检索地图

| 检索词 / 旧锚点 | 原文节 | 结果或注意事项 |
| --- | --- | --- |
| bo00-bo01-phase-audit / bo02-enum-kernel | 11–12 | 冻结、阶段诊断与枚举内核，观察不等于生产收益 |
| bo04-active-enum | 13 | 活动载荷；59分支内核7.4倍、小模块11.6%–14.4%；数组反例当时尚未修 |
| bo03-parser-transfer | 14 | HUA-D017数组反例关闭、Parser路径局部优化 |
| bo01-native-cpu-followup / bo01-native-cpu-closure | 15–16 | 前置30秒停止；后续标准查找索引CPU约降62%–65% |
| bo04-value-call-kernels / bo04-result-materialization | 17–18 | 值/调用内核；Result物化局部计数下降但整体仅小收益 |
| bo08-host-sema | 19 | C++普通Binary无用快照；14模块宿主CPU约降10.12%，不可当Hua自身收益 |
| bo08-hua-sema | 20 | Hua摘要实例化复制减少；当轮Parser CPU增加3.90%，无整体提速证据 |
| bo09-vm-slots | 21 | 最终R2；R1漏清deferred已修，不能用R1 SHA标最终结果 |
| bo10-gc-cost / bo10-flat-edges | 22–23 | GC归因与单遍连续边表；普通和诊断收益不能互换 |
| bo10-address-index / bo10-completion | 24–25 | 连续索引、112→32字节Record、每轮单访问器；普通本无逐顶点回调分配，旧诊断有；scratch/Arena候选有依据不采用 |
| bo11-scale-admission | 26 | 四规模结构/阶段证据、被否决模型与明确不放行判断 |

原始大日志在build中被Git忽略，换电脑不自动携带；源码、这份索引、原文和简洁结果可随Git迁移。继续执行前先核对本机证据是否存在，不能声称其已远程同步。

## 2026-10-20 来源／稀疏覆盖／跨函数版本试验

[过程、失败与最终决定](runs/2026-10-20-c04-symbolic.md)；[便携机读摘要](runs/2026-10-20-c04-symbolic-evidence.json)。三机制语义对照通过，真实C04总步骤回退，未接默认；物理重访168→153、逻辑work/passes保持，不是完整自举成功。原始日志在tests/artifacts/c04-symbolic-20261020。

## 2026-10-20 数字事实直接查询切片

[过程、停止原因与下一步](runs/2026-10-20-c04-direct.md)；[便携机读摘要](runs/2026-10-20-c04-direct-evidence.json)。最终73×3数字/复制策略、56×3来源合同及6项定向CTest通过；最终完整C04在宿主准备120秒停止，未进入执行，没有最终分析器/实际规模结果。中间版实际成本回退，不放行默认；下一步分离会话事实池与递归Value。0完整自身，原始日志tests/artifacts/c04-direct-20261020。

- 2026-11-07 P1文本/UTF-8（since23）：[运行记录](runs/2026-11-07-p1-text-utf8.md)、[提案](designs/2026-11-07-p1-text-utf8-proposal.md)。
- 2026-11-07 HUA-D038 P1端序打包（since24）：[运行记录](runs/2026-11-07-p1-pack.md)。
- 2026-11-07 HUA-D038 P1模板与千分位（since25）：[运行记录](runs/2026-11-07-p1-template.md)。
- 2026-11-07 HUA-D038 P1 Unicode大小写（since26）：[运行记录](runs/2026-11-07-p1-unicode-case.md)。
- 2026-11-07 HUA-D038 P1 JSON构造（since27，HUA-D005）：[运行记录](runs/2026-11-07-p1-json.md)。
- 2026-11-07 HUA-D038 P1 os参数与子进程（since28，HUA-D022）：[运行记录](runs/2026-11-07-p1-os-process.md)。
- 2026-11-07 HUA-D038 P1 File缓冲读写（since29）：[运行记录](runs/2026-11-07-p1-file-bulk.md)。
- 2026-11-07 S2-2a作用域复用与绑定槽：[运行记录](runs/2026-11-07-s2-2a.md)。

- 2026-11-18 [N1 Windows 自举与同步动态操作验收](runs/2026-11-18-n1-windows-acceptance.md)。
