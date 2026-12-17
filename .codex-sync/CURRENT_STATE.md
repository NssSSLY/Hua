# 当前状态

## 2026-12-07 · 阶段 1（步骤 3.1 + 3.2，HUAB 40）与 Linux 1.3～3.2 双端验收通过

基于 `main@1d35244` 完成 Step 2.3 + Linux 1.3～2.3 集中验收 + 阶段 1（3.1 & 3.2，尚未提交/推送 Git）：
- **3.1-A（`HUAB 40`）**：`std.stream.copy_n`（最多复制 `n` 字节，绝不探测第 `n+1` 字节）与 `std.fs.temp_dir`（跨平台排他唯一目录创建）。
- **3.1-B（纯 Hua SDK）**：`std/bufio.hua`（`ByteReader`/`ByteWriter` 接口、流适配器、`BufReader`、`BufWriter` 部分写重试不重复）与 `std/fsx.hua`（Level 1 `atomic_write_*` + 无回溯线性时间 `glob`）。
- **3.2-A/B**：`std/jsonx.hua`（RFC 6901 Pointer、严格不吞错 `get_*_or`/`get_*_opt`、RFC 7396 `merge_patch`、`diff`）与 `hua gen json` 语义模型代码生成器（实测 2000 轮嵌套 `Order` 编码：`Buffer` 直出较中间 `Json` 树提速 Win `1.42×` / Linux `1.63×`）。
- **双端验收**：Windows CTest 6/6 通过；Ubuntu Linux 虚拟机（`192.168.1.191`，零 Wasmtime 便携 SDK `116` 文件）12/12 CTest + `stage1_io_json_tests.py --sdk` 全部通过。[验收记录](knowledge/bootstrap-performance/runs/2026-12-07-stage1-io-json.md)

## 2026-12-06 · 步骤 2.3 网络底层基础（`std.ip` + `std.dns` HUAB 39，Windows 五路径通过且 `huaBin/` 已同步）

基于 `main@1d35244` 按用户确认方案落地步骤 2.3（尚未提交/推送 Git）：
- 新增纯 Hua SDK 模块 `std.ip`（`std/ip.hua`，不升 HUAB）：`Family`/`IpAddr`/`Cidr`/`SocketAddr`、RFC 5952 格式化、严格安全解析、8 项 SSRF 分类谓词与网段运算；
- 新增 C++ 内建薄原语 `std.dns`（`src/dns_stdlib.cpp`，`HUAB 39`）：`lookup_host`/`lookup_v4`/`lookup_v6`/`reverse_lookup`，接入 `TryFastSync` 字面量直通快路径、独立有界 DNS 阻塞池、超时与 Task 取消；
- `tests/net_step2_3_tests.py` 在 `huaBin/` 下完成 `ip_suite`（HUAB 35）与 `dns_suite`（HUAB 39）完整五路径验收，6 项 CTest（含 `net_step2_3` 与 `stdlib_contract`）全过；Linux 实机待验。[设计提案](knowledge/bootstrap-performance/designs/2026-12-06-step2-3-dns-ip-cidr.md) · [验收记录](knowledge/bootstrap-performance/runs/2026-12-06-step2-3-net.md)

## 2026-12-05 · 2.2 整批撤回

当前源码、运行时和 Windows SDK 已恢复至 2.1。新规划从应用用例验证开始。[路线](../docs/标准库设计与实现路线.md#concurrency-replan) · [撤回记录](checkpoints/2026-12-05-step2-2-withdrawal.md)

## 2026-12-04 · 步骤 2.1 系统信号

`std.signal` 六接口和 `Subscription` 已在 Windows 五路径验收并同步 `huaBin`。单 worker 投递和取消、真实 Ctrl+Break 以及最后一个订阅关闭后的旧行为恢复已验证。Linux 五路径验收入口已补齐，当前待可用 Linux 主机实跑。[最新检查点](checkpoints/2026-12-05-step2-1-linux-validation.md)。[验收](knowledge/bootstrap-performance/runs/2026-12-04-step2-1-signal.md) · [检查点](checkpoints/2026-12-04-step2-1-signal.md)

## 2026-12-04 · 步骤 1.6 基准与格式化

`@bench`／`hua bench` 和 `hua fmt` 已实现并同步到 Windows `huaBin`。定向 CTest 6/6，另验收普通运行时和 16 次聚焦词法差分。旧自举词法整组受 90 秒监督上限中止。Linux 验收继续暂停。下一项 2.1 `std.signal`。[本轮记录](knowledge/bootstrap-performance/runs/2026-12-04-step1-6-bench-fmt.md)

## 2026-12-04 · 步骤 1.5 TOML 与 INI

两种配置格式已作为纯 Hua SDK 模块交付。本地 Windows `huaBin` 五路径通过，TOML 官方用例有效 185/185、无效 371/371，定向 CTest 7/7。Linux 验收暂缓。[验收](knowledge/bootstrap-performance/runs/2026-12-04-step1-5-config.md) · [检查点](checkpoints/2026-12-04-step1-5-config.md)

## 2026-12-04 · 1.1—1.4 P0／P1／P2 修复

正则标量边界、零宽与累计工作量，时间 Task 快照、CLI 缺值，右拆分空串合同已修复并完成 Windows 五路径复验。本地 `huaBin` 已同步。[回归记录](knowledge/bootstrap-performance/runs/2026-12-04-stdlib-audit-fixes.md)

## 2026-12-04 步骤 1.4 `std.cli`

纯 Hua CLI 模块已实现。Windows 独立候选 SDK 的 AST、源码 VM、宿主 HUAB、自举 HUAB 和独立 EXE 全过，包括真实 argv、错误退出码及帮助顺序。重装配 `huaBin`，更新 24 项，SDK 清单 105 项与工具链清单 5043 项摘要一致。Linux 验证暂停。下一个路线项为 1.5 TOML／INI。[验收](knowledge/bootstrap-performance/runs/2026-12-04-step1-4-cli.md) · [检查点](checkpoints/2026-12-04-step1-4-cli.md)

## 2026-12-04 设计与实现审查

[1.4 与 1.5 提案](knowledge/bootstrap-performance/designs/2026-12-04-cli-toml-ini.md)保留原始方案，1.4 和 1.5 已实施。[审查](knowledge/bootstrap-performance/runs/2026-12-04-cross-module-review.md)含 Windows 实测与源码发现，修复待选。[检查点](checkpoints/2026-12-04-design-review.md)。

## 2026-12-03 步骤 1.3 `std.time`（HUAB 37）

新增两个不可变类型和 10 个入口。Windows CTest 4/4，598 个时区在 8 个时刻的偏移与 Python 对照全部一致。独立 Windows 候选 SDK 五路径通过。 Linux 验收按用户要求暂停。[验收记录](knowledge/bootstrap-performance/runs/2026-12-03-step1-3-time.md) · [检查点](checkpoints/2026-12-03-step1-3-time.md)

## 2026-12-03 步骤 1.2 `std.regex` PikeVM 与 `Match` 深化验收（`HUA-D044`，`since 36 / HUAB 36`，`huaBin/` 已同步）

- **引擎升级与 12 项新增函数**（`std.regex` 6 → 18 项，新增不可变值类型 `std.regex.Match`）：严格线性时间 PikeVM，支持 `(?<name>...)`/`(?P<name>...)` 命名捕获、`(?:...)`、标志位 `i`/`m`/`s` 与内联标志、非贪婪量词 `*?`/`+?`/`??`/`{m,n}?`、`\b`/`\B`；新增 `compile_with`、`escape`、`group_names`、`captures`/`captures_all`、`match_group`/`match_name`/`match_span`/`match_len`、`replace`/`replace_expand`/`replace_all_expand`（保留原 `replace_all` 字面替换向后兼容）。
- **验收与 `huaBin/` 同步**：`tests/regex_step1_2_tests.py` 与 `tests/strings_step1_1_tests.py` 五路径（AST、Register VM、Host HUAB 36/35、Selfhost HUAB 36/35、Native `--release`）全过；重建 PCH、原生 `hua-generator.exe`（`632c327a...`）与 `hua-archive.exe`（`d22ba973...`），达成 `seed == native C2`（`20801776...`，`36.69 s`）；同步 22 文件至 `huaBin/`（103 项清单哈希通过），CTest `register_vm` 与 `stdlib_contract` 全过。[验收记录](knowledge/bootstrap-performance/runs/2026-12-03-step1-2-regex.md)

## 2026-12-03 步骤 1.1 `std.strings` 深化验收（`HUA-D044`，`since 35 / HUAB 35`，`huaBin/` 已同步）

- **16 项新增函数**（`std.strings` 44 → 60 项）：`cut`/`cut_last`、`strip_prefix`/`strip_suffix`、`rsplit`/`rsplit_n`、`splitlines`、`trim_chars`/`trim_start_chars`/`trim_end_chars`、`is_blank`/`is_ascii`/`is_ascii_digit`/`is_ascii_alpha`/`is_ascii_alnum`、`reverse_runes`。
- **附带修复 P3 遗留缺陷**：`src/runtime_abi.cpp` 的 `hua_rt_monotonic_ns()` 改为复用 `hua::monotonic_now_ns({})` 共享进程相对原点，修复子调用 `MethodJit` 下 `release_main.hua` `elapsed_ms()` 误判 600 秒构建预算耗尽的问题。
- **验收与 `huaBin/` 同步**：`tests/strings_step1_1_tests.py` 五路径（AST、Register VM、Host HUAB 35、Selfhost HUAB 35、Native `--release`）全过；重建原生 `hua-generator.exe`（`0e9151be...`）与 `hua-archive.exe`（`a1b296d3...`），达成 `seed == native C2`（`58f2b4ff...`），同步 12 文件至 `huaBin/`（103 项清单哈希校验通过），`register_vm` 与 `stdlib_contract` CTest 2/2 通过。[验收记录](knowledge/bootstrap-performance/runs/2026-12-03-step1-1-strings.md)

## 2026-12-03 P3 全套落地与双端验收（`main@687320b` 已推送，`huaBin/` 已同步）

基于 `main@b0ea13b` 完成 Linux 实测两项修复与 P3 全部 5 项模块，已提交推送至 `origin/main@687320b` 并完成 Windows + Ubuntu Linux x86_64 双端实测验收：
- **Linux 实测修复**：`src/tcp_socket.cpp` 启用 `TCP_NODELAY`，Ubuntu HTTP/1.1 并发由 `199.4 req/s`（P50 `41.12 ms`）跃升至 **`6,244.6 req/s`（P50 `0.843 ms`，`31.3×`）**；`src/register_vm.cpp` 修复 `$std$time$monotonic_ns` 并新增 `R::Call` 子调用级 `MethodJit`，`fib(32)` Windows 提速 `7.79×`（`11.896 ms`）、Linux 提速 `8.44×`（`12.773 ms`）。
- **P3-A（`HUA-D013`）**：`CMakeLists.txt` + `src/external.cpp` + `src/native_linux.cpp` 实现 `HUA_ENABLE_WASMTIME=OFF` 可选构建，Windows 与 Linux 零 Wasmtime 构建均验收通过。
- **P3-B（`HUA-D043`）**：落地 `hua run --profile-cpu`（`include/hua/profiler.hpp`）与 `hua debug`（`src/dap.cpp` stdio DAP 服务），Windows 与 Linux `p3_profile_debug_tests.py` 均全过。
- **P3-C（`HUA-D042`）**：新增 `scripts/package-linux-sdk.sh`，Ubuntu 实测打包、`install.sh` 一键安装及 `--release` ELF（`4.962 ms`）全过。
- **P3-D（`HUA-D032`）**：新增 `hua.lock`（`hua.lock.v1`）与 `hua pkg lock/check`（`src/pkg_lock.cpp`），Windows 与 Linux `p3_pkg_lock_tests.py` 均全过。
- **P3-E（`HUA-D014`）**：新增纯 C11 嵌入 API `include/hua/embed.h` + `src/embed.cpp`，`tests/embed_c_tests.c` 在 `clang -std=c11 -Wall -Wextra -Werror` 下通过。
- **回归与下一步**：8 项核心 CTest 全过，`huaBin/` 已同步（103 项清单哈希通过）。下一阶段已登记 `HUA-D044`（`strings`/正则/I/O/JSON 标准库深化）与 `HUA-D045`（C/C++ 与 Python 外部库引用工作流），并关联 `HUA-D012`（网络库）/ `HUA-D022`（数据库驱动），待用户选择首个实施切片。[验收记录](knowledge/bootstrap-performance/runs/2026-12-03-p3.md)

## 2026-12-03 P2 收口（Windows + Ubuntu Linux x86_64 全套验收通过，`huaBin/` 已同步）

- **Windows**：8 项 CTest（CLI、LSP、诊断、VM、枚举、TCP/HTTP 含 9 路空闲长连接与阻塞线程池扩容）全过；自举 `check` 实测嵌套多错误聚合；候选 SDK 达成 `g1 == g2` 与 `C2 == C3`（`f329c965...`，`6,909,908` 字节）并已同步至 `huaBin/`（99 项清单校验及 SDK 回归全过）。
- **Ubuntu Linux x86_64**：修复 `tcp_socket.cpp` `ENOTCONN` 与 `http_curl.cpp` `CURLOPT_PROXY ""` 两处 Linux 平台差异后，全套验证 `PASS`（8 项 CTest、Linux SDK 安装、`--release` ELF 与失败保旧、libcurl HTTPS/SSE、POSIX 流式子进程及跨平台运行 Windows 生成的 HUAB）。[验收记录](knowledge/bootstrap-performance/runs/2026-12-03-p2.md) · [检查点](checkpoints/2026-12-03-p2.md)

## 2026-12-02 P2 D007 首片

CLI 与 LSP 共享检查诊断聚合。Windows 6 项 CTest、SDK CLI 与 LSP 以及原生发布冒烟回归通过。已同步 `huaBin/`，97 项清单全部匹配。[验收](knowledge/bootstrap-performance/runs/2026-12-02-p2-d007-diagnostics.md) · [检查点](checkpoints/2026-12-02-p2-d007.md)

## 2026-12-02 P1 收口与 `huaBin/` 同步（`HUA-D041` 已验收，`HUA-D028` 阶段收口）

- **深调用与栈安全（`HUA-D041` 已验收）**：Windows `default` 与 `compiler` 调用深度上限提至 `1024`，寄存器按分段按需扩容，方法级 JIT 按可用原生栈选择执行路径；`deep-scalar`/`deep-record`/`deep-overflow` 在 `interpret` / `run` / `run --release` 三路径全部通过。
- **容器基准达标（`HUA-D028`）**：标量扁平 Map 读取直达与安全计数循环预分配、`Buffer` 直线计数循环批量写入与单字节 `split` 提速已落地。同机 Clang `-O2` 30 样本中位数：`map[int]int` **`1.168×`**（`10.146` vs `8.689 ms`），`Buffer` 写+拆分 **`1.010×`**（`3.028` vs `2.999 ms`），两项均达成 `≤ 1.2×` 目标。
- **自举热点与 `fork_values` 结论**：C04 双站点整数键、调用点字段投影与 `types.hua` 写回过滤/句柄转移将 16 模块步数由 `868.70M` 降至 `863.14M`；`fork_values` 经纯净交错 A/B 验证无墙钟净收益（`180.58s` vs `176.78s`）已撤回（保留 `MapEntries::copy_values`）。实测确认 99.1% 步数仍在通用 `RegisterVM` 解释器中，后续自举墙钟提速需转向 VM 执行层/JIT 覆盖真实代码。
- **`huaBin/` 同步与验证**：已同步 22 份构建产物与 `manifest.json`（全部 97 项哈希校验通过），重建原生 `hua-generator.exe`（`20ab91e8...`）与 `hua-archive.exe`（`de6ec45a...`），达成 `C2 == C3` 逐字节不动点（`c1275b1d...`，`863,138,598` 步，`peak_calls 53`）；`register_vm_tests.py` **66/66** 与 CTest `register_vm`/`huac_cache`/`stdlib_contract` **3/3** 通过。[P1 整体验收记录](knowledge/bootstrap-performance/runs/2026-12-02-p1-integrated.md) · [检查点](checkpoints/2026-12-02-p1-closeout.md)

## 2026-12-02 HUA-D040 补验与 P1 基线

Windows SDK 已同步整数边界、循环回退、JIT 执行计数与发布缓存默认旁路。61 组 VM 差分、旧缓存隔离和 SDK 发布缓存验收通过。P1 三轮完整自举基线默认 VM 131.320 秒、原生 17.246 秒。阶段探针 C04 能力分析为 72.835 秒，约占 59.5%。[证据](knowledge/bootstrap-performance/runs/2026-12-02-d040-follow-up-p1.md)

## 2026-12-02 HUA-D040 预算与缓存修复

方法级 JIT 逐指令检查预算，源码与 HUAB 的两项新增差分覆盖块中超限和超限前输出。磁盘 `.huac` 及其伴随字节码读写已停用，进程内 JIT 照常生成和执行。Windows `huaBin` 宿主及语义库已同步。[验证记录](knowledge/bootstrap-performance/runs/2026-12-02-d040-jit-budget-and-cache.md)

## 2026-12-02 现状综合评估与 Step 3 复核勘误（基于 `main@8d21ef9`）

完成围绕性能、安全性、实用性、易用性、生态与可构建程序边界的全面评估，并已登记 `HUA-D040`–`HUA-D043` 及更新 `HUA-D028`：
- **P0 优先修复（`HUA-D040`）**：(1) 实测方法级 JIT 在基本块入口一次性扣步导致预算耗尽时报行偏至块首、步数偏多（`1,000,004` vs 解释器 `1,000,001`）且块内超限前 `print` 可能丢失；(2) `.huac` Tier 1 的 `key_hash` 为无密钥 SHA-256（可被写缓存目录的进程伪造执行任意机器码）且 `abi_hash` 未纳入编译器构建版本。
- **性能与测量修正（`HUA-D028`）**：整数/Point/`List<int>`/`map[string]int` 已达标，但 `map[int]int`（`2.71×`）、Buffer 写入（`3.17×`）、hello `.huab` 命中缓存略慢待查，且 16 模块 `C3` 自举仍约原生 `C2` 的 `8.6×`（`83.9 → 77.7 s` 为单次测量且方法级 JIT 几乎不覆盖自举代码，不可归因 Step 3）。
- **P1–P3 下一步**：P1 为真实代码覆盖（字符串、结构体字段写、`Result`/`?`、方法调用）、提高默认调用深度（`HUA-D041`，当前 `128` 导致 `down(500)` 触发 `E4099`）与补齐 `map[int]int`/Buffer；P2 为 Linux x86_64 移植（`HUA-D042`）、TCP/HTTP 服务端与多错误/`Result` 便利语法；P3 为 `.pclntab` 调试器与剖析入口（`HUA-D043`）、远程包注册与 VM 嵌入 C API。[完整评估报告](knowledge/bootstrap-performance/designs/2026-12-02-status-and-next-directions.md)

## 2026-12-02 Step 3 完成：方法级 x86_64 编译、`.pclntab` 冷路径诊断与 `.huac` 持久化编译缓存

基于 Step 0–2 完成 Step 3 收官（尚未提交/推送 Git）：
- 冻结 96B `MethodVmCtx` 与 `RuntimeSymbolId` 重定位符号表；在 `X64Emitter` 新增 `call_rel32`、`mov_imm64_reloc`、`PcLnEntry` 与 `CodeArena::publish_relocated()`；新增 `include/hua/method_jit.hpp` / `src/method_jit.cpp` 实现闭合标量调用图（含递归/互调）的方法级 x86_64 编译与 `.pclntab` 冷路径 `called from` 诊断还原。
- 新增 `include/hua/huac.hpp` / `src/huac.cpp` 落地 64B 头 `.huac` 持久化编译缓存并接入 `hua run`：Tier 1 直接加载执行 `.text`/`.rodata`/`.reloc`/`.pclntab`（跳过前端与 VM），Tier 2 为通用多模块 `.hua` 缓存伴随 `.huac.huab`，支持闭包 `mtime`/`size`/`SHA-256` 校验与损坏自愈。
- 同机实测：10 模块 250 函数 `.hua` 冷启动由 `39.489 ms` 降至 **`9.455 ms`（`4.18×`，持平空 C++ `-O2` EXE 启动 `9.689 ms`，进程内 `< 1 ms`）**；递归 `fib(32)` 由 `110.899 ms` 降至 **`21.766 ms`（`5.09×`）**；完整 16 模块 `C3` 自举墙钟由 `83.932 s` 再降至 **`77.695 s`（-7.4%，较 Step 1 累计 -34.3%）**，SHA-256（`d1ccd905...`）与精确步数（`868,695,635`）完全一致。
- `huac_cache_tests.py`（8/8）、`register_vm_tests.py`（55/55）、`concurrency_tests.py`（69/416）与 Step 2 基准全过，`huaBin/` 已同步。[验收记录](knowledge/bootstrap-performance/runs/2026-12-02-inproc-x64-step3-huac-cache.md)

## 2026-12-01 Step 2 完成：`HuaMapHeader` / `HuaStr` / `HuaBufHeader` 快路径与 `MapEntries` 扁平存储

基于 Step 0 + Step 1 完成 Step 2（尚未提交/推送 Git）：
- 冻结 24B SSO `HuaStr`、48B `HuaMapHeader`、32B `HuaBufHeader` 与 10 项零装箱 `extern "C"` 帮手；在 `MapEntries` 新增 `FlatIntSlot` 与 22B SSO `FlatStrSlot`（透明按需物化、GC 跳过扁平标量 Map）；`X64Emitter` 与 `NativeLoopLowerer` 接入 `"prefix" + format_int(n, 10)`/`str(n)` 零堆分配消除、Map 读写与 Buffer 写入热循环。
- 同机预热对照 C++ `-O2`：`map_str_50k` **`12.29 ms`**（**`1.12×` C++ `10.99 ms`，`3.44×` 提速**）、`map_int_100k` **`12.34 ms`**（`3.50×` 提速）、`buf_str_100k` **`7.94 ms`**（`3.60×` 提速，Buffer 写入循环 `24.0 → 1.77 ms`）。
- 55 组寄存器 VM 差分、7 项定向回归与 `huaBin` SDK 回归全过；完整 16 模块 `C3` 自举墙钟由 `118.21 s` 降至 **`83.93 s`（-29.0%）**，SHA-256（`d1ccd905...`）与精确步数（`868,695,635`）完全一致。下一阶段为 **Step 3（方法级/全模块 LIR + `.pclntab` + `.huac` 持久化编译缓存）**。[验收记录](knowledge/bootstrap-performance/runs/2026-12-01-inproc-x64-step2-map-str.md)

## 2026-12-01 Step 0 + Step 1 完成：稳定 `List<int>` C ABI + 进程内轻量 `X64Emitter` 替换 Wasmtime

基于 `main@ae89700` 完成进程内 x86_64 发射器路线 Step 0 与 Step 1（尚未提交/推送 Git）：
- 新增 `include/hua/runtime_abi.hpp`/`src/runtime_abi.cpp` 冻结 `HuaListI64Header`（48B）与 `NativeVmCtx`（40B）稳定 C ABI；新增零依赖 `src/x64_emitter.hpp`（严格 W^X `CodeArena` + `X64Emitter`），彻底替换 `src/register_native.hpp` 中的 Wasmtime 路径，并在 `src/register_vm.cpp` 支持单函数多段热循环独立编译与 `List<int>` 零装箱热循环（含写循环部分提交去优化）。
- 同机预热对照 C++ `-O2`：`int_loop_5M` `12.37/12.73 ms`（`0.99×/1.01×` C++ `12.55 ms`）、`point_mod_2M` `6.02/5.97 ms`（`1.05×/1.04×` C++ `5.72 ms`）、`list_vec_300k` **`1.50/1.50 ms`**（**`0.66×` C++ `2.28 ms`，反超 `1.52×`，较 Wasmtime `15.61 ms` 提速 `10.4×`**）。
- 51 组寄存器 VM 差分、5 项定向回归、完整 16 模块 `C3`（`d1ccd905...`，`868,695,635` 步）与 `huaBin` SDK 回归全过；下一阶段为 Step 2（`HuaMapHeader` + `HuaStr` 快路径）与 Step 3（方法级编译 + `.huac` 持久化缓存）。[验收记录](knowledge/bootstrap-performance/runs/2026-12-01-inproc-x64-step0-step1.md)

## 2026-12-01 普通 run `PlainRecord` 固定布局结构体 + `range` + 直接调用热点

共享寄存器 VM 原生热循环层已支持全 `int`/`bool` 固定布局 `PlainRecord` SROA、`for i in 0..n`（`R::IterNext`）与动态上界守卫、最多 4 层无环纯直接调用内联及精确步权计步。200 万次迭代 4 字段 `Point` + `step(p, i)` 对照 Clang `-O2`：取模版源码 `8.126 ms`（`1.000×`）、HUAB `8.242 ms`（`1.014×`，提速 `59.1×`），位掩码版 `1.520/1.526 ms`（提速 `298.9×`）。46 组寄存器 VM 差分（含迟发 `E4002`、预算/调用深度 `E4099` 与只读值复制）、4 项定向 CTest、完整 16 模块 `C3`（`d1ccd905...`，`868,695,635` 步）与 `native_perf_batch1_tests.py --sdk huaBin` 全过；本地 `huaBin` 已同步（尚未提交/推送 Git）。[验收记录](knowledge/bootstrap-performance/runs/2026-12-01-direct-run-plain-record-call-tier.md)

## 2026-12-01 普通 run 整数热循环

按用户确认，对标入口为普通源码和 HUAB run。本地 huaBin 的整数稳态为源码 4.950 ms、HUAB 5.011 ms，对应较快 C/C++ 的 1.088×、1.102×。首次端到端和其他四项未达标。完整 C2/C3 不动点、精确计步和 41 个差分通过。[验收记录](knowledge/bootstrap-performance/runs/2026-12-01-direct-run-integer-tier.md)

## 2026-12-01 C/C++ 1.20 倍实施与验收

本地 huaBin 已装入受限内联、列表循环检查消除和发布缓存紧凑摘要。原生整数、Point、List 和 Map 通过当前 C/C++ 对照。HUAB AOT 实验整数 1.01×、Point 1.09×，剩余字符串、缓存启动及 AOT 入口和完整自举覆盖。[验收记录](knowledge/bootstrap-performance/runs/2026-12-01-c-1p2-implementation.md)

## 2026-12-01 原生字符串和 VM 七步优化

原生 Map 预热 10.20 → 3.96 ms，拼接拆分 14.71 → 8.33 ms。 完整 C2/C3 一致。VM 采用记录传返及字符串视图查找。架构评估优先按类型归因值复制、类型检查与 GC。[本轮记录](knowledge/bootstrap-performance/runs/2026-12-01-native-and-vm-seven-steps.md)

## 2026-11-30 原生 format_int 直调验收

Map 预热 36.57 → 10.25 ms，拼接拆分预热 30.28 → 15.03 ms。huaBin 已同步。四路径、非法进制诊断和完整标准库合同通过。[实测记录](knowledge/bootstrap-performance/runs/2026-11-30-native-format-int.md)

## 2026-11-28 HUAB 寄存器列表融合、PlainRecord 标量传播、对齐修复与原生 `float(int)` 直发验收

基于本地工作区完成四项优化并重装 `huaBin/`（尚未提交/推送 Git）：
- **对齐修复与 `ListData` 快径**：`src/register_vm.cpp` 增加 `-falign-functions=64 -falign-loops=32` 消除 Step 2A 的 `+6%` 回退，`ListData` 缓存 `int_storage`、`binary_stdlib.cpp` 补齐 `List<int>` 标量快径；预热 `w02_int_loop` `80.08 → 68.22 ms`（`-14.8%`，反超 `step2` `10.0%`）。
- **寄存器 VM `list.* + unwrap` 融合（Step 2B）**：新增 `R::ListLen`/`ListGetI`/`ListSetI`/`ListAppendI` 与 `VLoad` 消除；预热 `w04_list_vec` `214.62 → 16.04 ms`（`13.4×`），端到端 `225.84 → 28.55 ms`（`7.9×`），保持 `14.52 MiB` 峰值工作集。
- **寄存器 VM `PlainRecord` 标量传播与直建快径（Step 2C）**：新增 `R::PlainMakeStruct`/`PlainInitField`/`PlainBind`/`PlainField`；预热 `w07_struct_compute` `222.38 → 90.89 ms`（`2.45×`），端到端 `238.10 → 103.87 ms`（`2.29×`）。
- **原生 `float(int)` 直发**：`selfhost/native_cpp.hua` 对 `int`/`float` 参数的 `float(x)` 直发 `static_cast<hn::F>(x)`；预热 `w10_float` `216.58 → 8.23 ms`（`26.3×`，追平 C++ `-O2` `8.10 ms`）。
- **不动点与回归**：`huaBin/` 16 模块 `G1 == G2` C++（`56152bac...`）与 `C2(9.02s) == C3(100.62s, 868,695,635 步)` 逐字节不动点（`d1ccd905...`）通过，9 项 VM/运行时回归与 5 项 SDK 回归全过。[实测记录](knowledge/bootstrap-performance/runs/2026-11-28-huab-vm-list-struct-native-float.md)

## 2026-11-28 HUAB 整数列表连续存储验收

30 万项列表峰值工作集 58.34 → 14.55 MiB，预热 223.47 → 212.67 ms。原生桥、任务隔离与 18 项定向 CTest 通过。固定 C2 与完整 C3 逐字节一致。下一切片为寄存器 List 操作与 unwrap 融合。[实测记录](knowledge/bootstrap-performance/runs/2026-11-28-huab-int-list-storage.md)

## 2026-11-28 对标 C++ `-O2` 性能攻坚第一批完成 + 第二、三批方案落盘

基于本地最新工作区完成第一批原生性能改造并重装 `huaBin/`（尚未提交/推送 Git）：
- **算术与标量快径**：原位内联 `bit_and`/`bit_or`/`bit_xor`/`shl`/`shr`/`ipow`、非负 `floor_div`/`mod` 快径与头文件内联 `enter_scalar`/`leave_scalar`，消除纯表达式 `({...})` 包裹并放开 `supports_scalar()` 位运算白名单；预热 `02_int_loop` 由 `122.06 ms` 降至 **`4.55 ms`（`26.8×`，追平 C++ `-O2` `4.53 ms`）**，EXE 由 `2.13 MiB` 缩至 `0.46 MiB`。
- **`std.list` 全内联、基数排序与 `unwrap` 窥孔融合**：清零 `std.list` 剩余 11 项桥接与 `std.bytes.{len,at}`，实现 64 位空趟跳过基数排序 `radix_sort_i64` 与 `unwrap(list.get/append/set)` / `unwrap(bytes.at)` 融合；预热 10 万整数排序由 `27.39 ms` 降至 **`0.94 ms`（`29.1×`，反超 C++ `std::sort` `1.94 ms` 达 `2.05×`）**，内存 `27.29 → 9.33 MiB`；`08_file_io` `27.28 → 11.40 ms`、`04_list_vec` `18.97 → 12.53 ms`。
- **未逃逸 POD 结构体去 `RecordStorage` 包装**：静态收集 `e.pinned`，纯值结构体直出扁平 POD `struct` + 标量 `inline capture_value/clone`；`07_struct_compute` `18.10 → 13.29 ms`、`03_fib_rec` `22.94 → 13.48 ms`。
- **不动点与文档**：`huaBin/` 达成 `G1 == G2` PE/C++（`0353c36b...` / `1c8eb764...`）与 `C2(9.64s) == C3(98.46s)` 不动点（`d1ccd905...`）；`native_perf_batch1_tests.py` 与 `stdlib_contract` 全过。第二、三批任务级方案已写入 `docs/VM与自举性能改造分析.md` 0.3 节与 [方案文档](knowledge/bootstrap-performance/designs/2026-11-28-cpp-parity-batch2-batch3-plan.md)（按用户要求，完成后移除活文档中的待办方案描述）。[实测记录](knowledge/bootstrap-performance/runs/2026-11-28-native-perf-batch1-vs-cpp.md)

## 2026-11-27 `selfhost/` 收尾：编译期 `const` 折叠、`@test`/属性与 `HUA-D010` 警告清零

基于 `main@0c2afec` 完成三项自举收尾工作（尚未提交/推送 Git；`HUA-D036`/`HUA-D037` 按用户安排列入后续待办）：
- **编译期 `const` 折叠**：`selfhost/{types,lowering}.hua` 替换原 `E8201`，支持标量字面量、前序 `const` 引用、一元/二元算术逻辑位运算折叠并降级为折叠字面量 `Let`，与宿主对齐溢出 `E4002`、除零 `E4004`、负整数幂/移位越界 `E4005` 及非常量 `E3007`。
- **`@test` 与全部 6 项属性**：`selfhost/{parser,types}.hua` 补齐 `@deprecated`/`@doc`/`@inline`/`@noinline`/`@entry`/`@test` 解析校验（`E2002`）与 `@test` 顶层/无参/非异步/`void` 或 `Result<void,E>` 语义核验（`E3004`）。
- **`HUA-D010` Clang `-Wreturn-type` 清零**：`selfhost/native_cpp.hua` 对无通配符穷尽枚举/`bool` `match` 追加 `else{hn::fail(...,"invalid match discriminant","E4001");}`（`[[noreturn]]`），同时补齐原生 `~` 与浮点 `**` 代码生成；13.3 MiB 完整 `g2-self.cpp` 通过 Clang `-Wreturn-type -Werror=return-type` 0 警告门禁。
- **不动点与验收**：重装配 `huaBin/` 达成 16 模块 `G1 == G2` PE/C++（`abaa6424...` / `ffbccc3a...`）与 `C2(9.42s) == C3(93.12s, 873,558,023 步)` HUAB 逐字节不动点（`d1ccd905...`，`6,746,020` 字节，`100,911` 指令，`format 17`）；`tests/selfhost_const_test_attr_tests.py --sdk huaBin`（四路径 + `hua test` + `-Werror=return-type` + 13 项负例，`5.18s`）、`selfhost_methods_interface_generics_tests.py`（`3.72s`）与 `step5_direction_a_tests.py`（`3.38s`）全过。[验收记录](knowledge/bootstrap-performance/runs/2026-11-27-selfhost-const-test-d010.md)

## 2026-11-27 方向 B1/B2/B3 完成：`selfhost/` 补齐固有方法、`interface` 与显式用户泛型

基于 `main@269e76c` 完成方向 B1/B2/B3（尚未提交/推送 Git）：
- **B1 固有方法**：`selfhost/{parser,modules,types,lowering,bytecode,bytecode_verify,archive,native_cpp}.hua` 支持 `struct`/`enum` 上 `fn Type.method(...)`、隐式 `self`、传递 `mutating` 不动点推断、`E3003`/`E5003` 及 `--release` `v_self` 传参（排除 `enum-constructor`）。
- **B2 结构化 `interface`**：`selfhost/` 支持 `interface Name { [mut] fn m(...) ... }`、结构满足检查、`I{}` 构造与直接调用拒绝（`E3004`）、HUAB 接口结构与抽象原型、`native_cpp.hua` `hn::Interface<Tag>` + `switch(v_self.object.tag)` 动态派发、`mut` 借用与 `clone`。
- **B3 显式用户泛型**：`selfhost/parser.hua` 支持 `struct/fn <T, U>`（`E2006`）、`pending_gt` `>>` 嵌套拆合及后缀特化；新增 `selfhost/generics.hua` 在 `modules.hua` `collect()` 前执行 AST 级单态化（上限 128、`E3010`、跨模块嵌套泛型别名前缀重映射、无泛型零克隆快路径与新后序根节点）。
- **不动点与验收**：重装配 `huaBin/` 达成 16 模块 `G1 == G2`（`d9dafe29...`）与 `C2(19.94s) == C3(158.69s, 848,906,965 步)` HUAB 逐字节不动点（`669d061e...`，`6,506,831` 字节）；`tests/selfhost_methods_interface_generics_tests.py --sdk huaBin`（B1/B2/B3 四路径 + 6 项负例，`10.51s`）、`tests/step5_direction_a_tests.py --sdk huaBin`（`7.56s`）及 3 项契约 CTest 全过。[验收记录](knowledge/bootstrap-performance/runs/2026-11-27-selfhost-methods-interface-generics.md)

## 2026-11-27 方向 A 完成：32 内建模块 / 422 内建函数 100% 四路径全通

基于 `main@39c577d` 完成方向 A（尚未提交/推送 Git）：
- **A1 `--release` 原生 `async/spawn/await/taskgroup` + `std.task`（9 项）**：`native_rt.hpp` 新增 `hn::Task<T>`、`Opaque<Tag>` `task_input`（活句柄 `E4104`）、`task_group_end`；`native_cpp.hua` 接入 `async-body`、`uses_tasks()` 自动启动纤程主循环及 9 项 `std.task` 挂起。
- **A2 19 项高阶回调标准库**：`selfhost/types.hua` 新增 `check_callback` 与 19 项签名推导，`native_cpp.hua` 直调 `native_algorithms.hpp` 零装箱 C++20 模板。
- **A3 `std.simd`（4 项）**：`selfhost/parser.hua` 放开 `import std.simd` 路径段。
- **不动点与验收**：重装配 `huaBin/` 达成 `C2(16.54s) == C3(125.47s, 794,922,023 步)` 不动点（`58cc4035...`）；`tests/step5_direction_a_tests.py --sdk huaBin`（`7.44s` 全 4 路径）及 3 项契约 CTest 全过。[验收记录](knowledge/bootstrap-performance/runs/2026-11-27-direction-a-422-stdlib-100pct.md)

## 2026-11-27 第 5 步第二波完成：零依赖流式 GZIP（`std.compress`）、5D 非回调标准库清零与 `packages/python/`（HUAB 33）

基于 `main@c72b40e` 完成第 5 步主体收官（第 4 步、`tests/` 清理与第 5 步第一/二波均在本地工作区，尚未提交/推送 Git）：
- **5B-gzip (`std.compress`, 4 函数)**：零三方 DLL RFC 1951/1952 实现（`include/hua/compress.hpp`、`src/compress_stdlib.cpp`），支持 `gzip_compress`/`gzip_decompress`/`gzip_reader`/`gzip_writer`、与 Python `gzip` 双向互操作、`max_bytes` 炸弹上限与 CRC32/ISIZE 校验，升级 `HUAB format 33`。
- **5D 非回调标准库清零**：在 `native_rt.hpp` + `selfhost/` 新增 `RngTag`、`OpaqueDeque<T>`、`sync_from_value` 原生 `List`/`Map` 就地修改回写及 `random`/`deque`/`heap`/`maps`/`sets`/`list`/`alg` 多态规则，标准库达 **32 内建模块 / 422 函数**（自举 `401/422`）+ **3 纯 Hua SDK 模块**。
- **5E `packages/python/`**：封装为 `hua.package.v1` 类型化包（`packages/python/{hua.package.json,package.hua,python_native.huam}`）。
- **不动点与验收**：重装配 `huaBin/` 达成 `G1 == G2`（`f616fe8e...`）与 `C2(19.87s) == C3(175.47s, 784,461,934 步)` 不动点（`36c7d6b3...`）；Wave 2（`15.09s`）、Wave 1（`41.19s`）全 4 路径及 `archives_extensions`/`module_contract`/`stdlib_contract` CTest 全过。[验收记录](knowledge/bootstrap-performance/runs/2026-11-27-step5-wave2-compress-5d-python.md)

## 2026-11-27 第 5 步第一波完成：纯 Hua `std.csv`、线性时间 `std.regex` 与流式子进程 `std.process.start`（HUAB 32）

基于 `main@c72b40e` 继第 4 步与 `tests/` 清理（释放 80,442 文件 / 11.74 GiB）后完成第 5 步第一波（均尚未提交/推送 Git）：
- **5A 纯 Hua `std.csv`**：新增第 3 个纯 Hua SDK 标准源码模块 `std/csv.hua`（装配至 `huaBin/src/std/csv.hua`），基于 `std.stream.Reader`/`Writer` 实现 RFC 4180 流式 CSV 读写。
- **5B 线性时间 `std.regex`（6 函数）**：新增 `include/hua/regex.hpp` + `src/regex_stdlib.cpp`（Thompson NFA，天然免疫指数回溯 ReDoS，导出不可变句柄 `std.regex.Pattern`）。
- **5C 流式子进程 `std.process.start`（6 函数）**：新增 `start/stdin/stdout/stderr/wait/kill`（避开关键字 `spawn`，导出活资源 `std.process.Child`，Windows `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE` + `PROC_THREAD_ATTRIBUTE_HANDLE_LIST` 隔离，禁止 `clone`/`spawn` `E3008`/`E4104`）。
- **HUAB 32、`huaBin/` 不动点与全路径验收**：标准库升至 31 内建模块 / 418 函数（自举 `343/418`、`--release` `334/418`、`22/31` 全通）+ 3 纯 Hua SDK 模块；重装配 `huaBin/` 达成 `G1 == G2`（`903837f6...`）与 `C2(19.39s) == C3(160.01s, 756,482,587 步)` 不动点（`c898b9e0...`）；`tests/step5_csv_regex_process_tests.py --sdk huaBin`（4 路径含 ReDoS/`E3008` 与 CSV+Regex→SQLite 干净目录 EXE，`40.66s`）及 `archives_extensions`/`module_contract`/`stdlib_contract` CTest 全过。[验收记录](knowledge/bootstrap-performance/runs/2026-11-27-step5-wave1-csv-regex-process.md)

## 2026-11-27 应用驱动路线第 4 步完成：`std.stream`、`std.url`/`std.http`（HTTPS）与纯 Hua `std.sse`

基于 `main@c72b40e` 完成应用驱动五步路线第 4 步（尚未提交/推送 Git）：
- **4A 流式 I/O（`std.stream`，14 函数）**：实现 `Reader`/`Writer` 不透明控制块（`Bytes`/`Buffer`/`File`/`HttpStream` 适配、短读/EOF=`nil`/限额/幂等关闭、`E3008`/`E4104` 隔离）。
- **4B URL 与 HTTPS 客户端（`std.url` 4 函数、`std.http` 14 函数）**：拆分平台无关 `HttpBackend` 与 Windows 零三方 DLL `WinHttpBackend`（`WINHTTP_FLAG_ASYNC` + `WinHttpCloseHandle`/`HANDLE_CLOSING` 退休真取消、`ca_cert_pem` 内存 `HCERTSTORE` 严格校验、跨源重定向剥离凭证头、`body_too_large` 与 4xx/5xx 正常 `Response`）。
- **4C 纯 Hua `std.sse`、HUAB 31 与全路径验收**：交付第二个纯 Hua SDK 标准源码模块 `std/sse.hua`（装配至 `huaBin/src/std/sse.hua`），修复 `native_rt.hpp` `OkV<std::nullopt_t>`；标准库升至 30 内建模块 / 406 函数（自举 `331/406`、`--release` `322/406`、`21/30` 全通）+ 2 纯 Hua 模块。重装配 `huaBin/` 达成 `G1 == G2`（`a978266e...`）与 `C2(17.34s) == C3(135.65s, 752,467,173 步)` 不动点（`74ae55d6...`）；`tests/step4_stream_http_sse_tests.py`（4A+4B+4C 四路径 + 三路径异步取消 + `E3008`）、`sqlite_package_tests.py` 与 `stdlib_contract` CTest 全过。[验收记录](knowledge/bootstrap-performance/runs/2026-11-27-step4-stream-http-sse.md)

## 2026-11-26 应用驱动路线第 3 步完成：Native ABI v2、随包 DLL 分发与 SQLite 扩展包

基于 `main@94e2442` 连续完成应用驱动五步路线第 2 步与第 3 步（尚未提交/推送 Git）：
- **Native ABI v2 与 `NativeHandle` 资源控制块**：新增 `HUA_NATIVE_ABI_V2 2`、`hua_module_entry_v2`、借用输入/宿主复制返回 `Bytes`、宿主代次 `HandleTable`（LIFO 退出析构于 `FreeLibrary` 之前，拒绝 `clone`/`spawn` 分别报 `E3008`/`E4104`）、可恢复 `Result<T, std.error.Value>` 与 `HUAB format 30 / native_abi 2`；拆分零 `wasmtime` `NativeExternalHost` 接入 `--release` 运行库。
- **随包 DLL 分发与首个原生扩展包 `packages/sqlite/`**：`hua.package.json` 支持 `native_libs` 平台伴随库声明；`hua build --release` 发布至 `<out_dir>/native/<pkg>/` 并纳入 N3 缓存输入与缓存命中恢复。`packages/sqlite/` 提供窄 C ABI v2 包装（含 `sqlite3_initialize()` 兼容 `SQLITE_OMIT_AUTOINIT`）与 Hua 参数绑定/事务封装。
- **代际不动点、四路径验收与百科错误码补全**：重装配 `huaBin/` 达成 `G1 == G2` PE/C++（`e17f22f9...` / `c56f1186...`）与 `C2(15.796s) == C3(124.828s, 743,192,893 步)` HUAB 逐字节不动点（`c23f98c8...`，`5,708,323` 字节）；`tests/sqlite_package_tests.py`（四路径 + 干净目录 + N3 缓存恢复 + 缺 DLL `E7001`）、`tests/native_abi_v2_tests.py`（含 6 项负向诊断）与 `stdlib_contract` CTest 全过；`docs/语言百科与设计核对.md`（`HUA-14.13`）已补齐全部 61 项现有诊断码（漏缺 0）。[验收记录](knowledge/bootstrap-performance/runs/2026-11-26-step3-sqlite-extension.md)

## 2026-11-26 应用驱动路线第 2 步完成：单一权威标准库合同与 103 项纯表项双端打通

基于 `main@94e2442` 完成应用驱动五步路线第 2 步（尚未提交/推送 Git）：
- **单一权威清单与防漏门禁**：新增 `selfhost/stdlib_manifest.json`（`hua.stdlib.manifest.v1`）与 `tests/tools/sync_stdlib_contract.py`，按模块两级分桶确定性生成 `selfhost/{catalog,signatures,archive,native_cpp}.hua`，随 `huaBin/src/compiler/` 装配并注册 `stdlib_contract` CTest（含 4 项篡改负向自检，`0.47s` 通过）。
- **8 模块 103 项双端打通**：修复 `selfhost/types.hua` 的 `std.math` 显式默认类型校验并补齐 `std.test.equal/not_equal`，一次性打通 `math`/`encoding`/`time`/`crypto`/`log`/`test`/`gc`/`process` 8 个模块。自举覆盖 `206 → 297/374`、原生 `--release` `185 → 288/374`，四路径全通内建模块 `10/27 → 18/27`，B 类纯表项缺口清零。
- **代际不动点与全量回归**：重装配 `huaBin/` 达成 `G1 == G2` PE/C++（`fd81223a...` / `31c3686a...`）与 `C2(15.733s) == C3(125.772s, 730,265,274 步, +0.28%)` HUAB 逐字节不动点（`725d5e32...`，`5,608,748` 字节，`format 17`）；`stdlib_batch2a_parity_tests.py`（12 项 `HUAB 6–28` 门禁、4 项 `E3004` 三端拒绝、8 模块四路径实跑含 `std.process`）、`local_package_cli_tests.py` 及 4 套 SDK 回归全过。[验收记录](knowledge/bootstrap-performance/runs/2026-11-26-step2-stdlib-contract.md)

## 2026-11-26 进度全景核对与第 2 步详细方案落盘（纯文档）

已完成当前五步应用路线与四大子系统的已实现程度/待办对比核对，并将第 2 步（单一权威标准库清单 `selfhost/stdlib_manifest.json` + 分桶生成/防漏校验器 + 首批 101 项纯表项与 `std.test.equal/not_equal` 共 103 项双端打通）的详细实现方案与 7 条验收标准记录至[设计文档](knowledge/bootstrap-performance/designs/2026-11-26-step2-stdlib-contract-plan.md)，同步更新 `docs/项目概览与进度.md`、`docs/设计决策与未决事项.md`、`docs/标准库设计与实现路线.md` 与 `.codex-sync/{TODO,INDEX}`。本轮仅文档更新，未修改生产代码，未新增测试运行，未提交/推送 Git。

## 2026-11-26 应用驱动路线第 1 步完成：仓库外本地多包 CLI 与首批标准库双端打通

基于 `main@d5cd1e2` 完成应用驱动五步路线第 1 步（尚未提交/推送 Git）：
- **双端本地路径包解析与 N3 缓存追踪**：在宿主 `ModuleLoader` 与自举 `selfhost/modules.hua` 同步落地 `hua.package.json`（`hua.package.v1`），支持 `/` 相对路径依赖、`@pkg/<name>/...` 统一逻辑源码标识、`std` 保留名拦截、唯一解码键校验、同名/传递菱形目录冲突拒绝（`E5004`）、包/模块循环拒绝（`E5002`）及 N3 外部包输入失效。
- **首批标准库扩面与两处自举边界修复**：自举支持升至 `206/374`（`HUAB 6–29`）、`hua build --release` 原生支持升至 `185/374`（`os`/`io`/`fs`/`file`/`buffer`/`strings`/`json`/`error` 等）；放开 `selfhost/parser.hua` 对二元 `Result<T, E>` 非 `string` 错误类型的限制，修复 `selfhost/native_cpp.hua` 空数组字面量 `[]` 切片判定与 `EmptySlice` 装箱边界。
- **代际不动点、SDK 重装与全路径验收**：更新 `huaBin/`（`5,129` 个清单文件），达成 `G1 == G2` C++ 不动点（`d62e0d32...`）与 `C2(14.756s) == C3(111.641s, 728,213,138 步)` HUAB 逐字节不动点（`bb3250bc...`）；仓库外三包 CLI（`audit_cli` + `logschema` + `reportfmt`）五路输出、跨包错误位置与退出码逐字节一致，36 项负例诊断对照、19 项定向 CTest 与 4 套 SDK 回归全部通过。[完整记录](knowledge/bootstrap-performance/runs/2026-11-26-step1-multi-package-cli.md)

## 2026-11-25 P0 收尾：C04 白盒单测恢复、第二台实体机复现与 huaBin 更新

在第二台 Windows x64 实体机基于 `main@60dcb67` 完成 C04 改造后的 P0 收尾（生产编译器与 C++ 运行时源码未改，尚未提交 Git）：
- **白盒单测恢复**：适配 `tests/capability_fixture_support.py` 及 3 项 C04 白盒单测，同步 `native_main.hua` 14 单元计数断言；定向 9 项 C04 CTest（含 3 项实验 `--source` 兼容测试）`9/9` 全部通过。
- **跨实体机字节复现与 `huaBin` 更新**：本机重编宿主后用 `hua build --release` 自举生成新版 `hua-generator.exe`（`17.45 MiB`，完整生成器 C++ 生成耗时 `30.16s → 6.41s`，`G1 == G2` PE 与 C++ 逐字节一致）和 `hua-archive.exe`（`16.97 MiB`）；原生编译 15 模块自身 `C2` `6.620s`、VM 运行 `C2` 编译 `C3` `61.855s`（`682,337,327` 步），`C2 == C3` 逐字节一致且与原机 SHA-256（`566b7a698e394c9f...`）100% 相同。
- **SDK 四套仓库外验收**：重装配官方 `huaBin/`（`5,129` 个清单文件，含 `src/compiler/origin_pool.hua`）与便携 ZIP（`127.32 MiB`），通过源码标准库、中文空格搬移与候选编译器修改重建（`113.68s`）、`hua run --release`（热运行 `98.4–106.0 ms`）及 29 项增量缓存验收。[完整记录](knowledge/bootstrap-performance/runs/2026-11-25-p0-c04-tests-and-huabin.md)

## 2026-11-24 C04 能力分析算法改造（分解式短 ID 来源池 + 只读操作表 + SCC 局部不动点）

已完成 `selfhost/capabilities.hua` 与新增 `selfhost/origin_pool.hua` 的四阶段改造并落盘（未改 C++ 运行时，未提交 Git）。
- **冻结 14 模块普通无埋点双端对照**：原生 `52.256s → 16.822s`（`3.11×`，峰值 `175.38 → 128.22 MiB`）；VM `266.516s → 130.835s`（`2.04×`，总步数 `1,260.05M → 624.77M` = `2.02×`，峰值 `963.85 → 925.83 MiB`）；双端 HUAB 与基线逐字节一致（`db6dcfcc3d8f0ad1...`）。
- **独立 C04 阶段独占墙钟对照**：原生 `62.608s → 9.210s`（`6.80×`），VM `336.173s → 73.469s`（`4.58×`），C04 步数 `934.62M → ~299.34M`（`3.12×`）；非 C04 阶段（`325.4M` 步）首次超过 C04。
- **正确性与自举固定点**：`capability_c04_tests.py`（`--unbounded --compatibility --extra-cases c04_call_cases.json --subset-probe --type-oracle --execution-probe`）`206/206`（`3,670` 检查）四路径通过；`capability_dependency_tests.py` 通过；15 模块更新后 `selfhost/` 完成 `C1(Native) → C2(17.185s) → C3(VM 166.628s, 682.34M 步)`，`C2 == C3` 逐字节一致（`566b7a698e394c9f...`）。
- **已知余项**：3 项直接抽取私有 `View.origins` 的白盒测试需适配 `tests/capability_fixture_support.py`；`huaBin` 预装二进制未重装配。[完整记录](knowledge/bootstrap-performance/runs/2026-11-24-c04-incremental-dataflow.md)

## 2026-11-24 Windows 源码原生直跑

hua run --release 可从 Hua 源码直接原生构建并执行，复用 N3.5 发布缓存。官方 huaBin 与 ZIP 已更新。源码 VM 的 Hello 中位 16.875 毫秒，原生直跑首次 906.107 毫秒、热运行 190.961 毫秒。[实测](knowledge/bootstrap-performance/runs/2026-11-24-local-run.md)


## 2026-11-24 Windows N3.5 发行

Hello 和标量两模块冷构建中位 0.784／0.798 秒，EXE 约 0.46 MiB。带容器两模块中位 1.960 秒、最大 2.013 秒，EXE 为 1.84 MiB。正式 ZIP 通过本机搬移，四类工作负载完成原始 PE 字节复现。[实测](knowledge/bootstrap-performance/runs/2026-11-24-n3-5-windows-release.md)


## 2026-11-23 Windows N3.4 按模块增量发布

完整原生生成器首次编译 13 个对象，用时 385.679 秒。仅修改词法器实现后重编 `lexer.hua` 一个对象，用时 70.031 秒。修改实际 `Token` 布局并由 Parser 读取新字段时只重编 Lexer 和 Parser。[记录](knowledge/bootstrap-performance/runs/2026-11-23-n3-module-objects.md)



## 2026-11-23 Windows N3.3 已验收

Windows N3.3 已验收。相同输入整次复用 EXE，生成内容相同可复用对象，仅运行库变化可复用对象并重新链接。完整原生生成器冷构建 415.461 秒，删除输出后 0.529 秒恢复同哈希 EXE，生成、编译与链接均跳过。[记录](knowledge/bootstrap-performance/runs/2026-11-23-n3-native-cache.md)

## 2026-11-23 Windows N3.1／N3.2 已验收

原生 SDK 已装配到 `huaBin`。仓库外普通应用单 EXE、源码标准库、HUAB 旧入口及原生归档均通过。候选生成器用 284.219 秒完成正式发布构建，源码改动令探针输出由 13 变为 5。[验收](knowledge/bootstrap-performance/runs/2026-11-23-n3-native-sdk.md)


## 2026-11-21 Windows N4.2D、N4.3、N4.4 已验收

原生 archive.exe 用 52.946 秒编译完整归档入口，产物与 303.662 秒的 VM 基准逐字节一致。无源码复跑及导入、预算、发布失败对照通过。原生 A → B → C 闭环通过，三份 C++ 一致，B、C 的归档同源逐字节一致，源码修改进入原生子代。[实施记录](knowledge/bootstrap-performance/runs/2026-11-21-n4-full-entries.md)

## 2026-11-21 Windows N4.2B／N4.2C 已验

C3 用 271.942 秒构建 Hua 生成器。Hua 生成的真实词法器通过 10 组 AST、源码 VM、HUAB 和 EXE 对照，移走词法器源码后复跑通过。接续 N4.2D 补齐两个真实编译入口的剩余依赖。[记录](knowledge/bootstrap-performance/runs/2026-11-21-n4-lexer.md)

## 2026-11-20 Windows N4.2A 已验

Hua 生成器可处理带 int、bool、string 或普通结构体字段的跨模块程序，并按 C05 顺序执行初始化。C3 在 247.634 秒内重建生成器，七组新差分、四组标量回归和两组产物保护通过。下一片接容器、可写位置和循环。[N4.2A 记录](knowledge/bootstrap-performance/runs/2026-11-20-n4-records.md)

## 2026-11-20 Windows N4.0／N4.1 已验

C3 构建 Hua 原生生成器并经 Clang/lld 生成标量 EXE。四个程序三路径一致，两个拒绝场景保护既有产物。改一条 Hua 生成规则后同一 EXE 的输出由 13 变成 5。已盘点两个编译入口的真实节点与依赖，后续推进 N4.2。[N4 首阶段验收](knowledge/bootstrap-performance/runs/2026-11-20-n4-scalar.md)

## 2026-11-20 Windows N2 整体完成

本机完成 N2.1–N2.5。支持普通 struct/enum 快照、捕获和直接递归的局部 async fn、确定的 IOCP 在途取消及资源归还。7 个源程序五路径一致，108 个原生差分、13 个拒绝、5 项定向 CTest 通过。C2/C3 用时 247.777／251.964 秒，逐字节一致，各通过 14 个正例和 17 个反例。C05/C06 的独立报告生成、宿主指令对照和实际执行也已通过。[Windows N2 验收](knowledge/bootstrap-performance/runs/2026-11-20-n2-final.md)

## 2026-11-20 N2.3 自举局部闭包

普通局部函数和带捕获的 spawn 已由 Hua 编译器生成并执行。原反例四路均输出 6，C1、C2、C3 各通过 10 正例／13 反例。两次完整自举分别为 254.482／246.491 秒，C2/C3 逐字节相同。[证据](knowledge/bootstrap-performance/runs/2026-11-20-n2-selfhost-closure.md)

## 2026-11-20 N2 按需快照、完成投递和载荷

模块快照只复制已知可达槽位，阻塞池和 Windows IOCP 按请求唤醒，协作让出直接入队。原生和 Hua 自举前端已通过 Bytes、Optional 和 Result 载荷。模块和让出负载端到端下降 40.7% 及 47.7%–51.1%。C2/C3 分别 280.219／249.356 秒，产物逐字节一致。N2.3 的 Hua 自举嵌套闭包与更广名义载荷仍待。[本轮记录](knowledge/bootstrap-performance/runs/2026-11-20-n2-followup.md)

## 2026-11-20 N2 Task 收拢优化

常见可安全丢弃的容器结果收拢时跳过深复制。显式等待仍交付独立副本。四个 Task 各返回 75,000 行时，端到端 HUAB 949.29 → 616.30 ms，原生 679.85 → 342.55 ms。Task 收拢切片完成，N2.3 的跨编译器闭包和更多载荷及 N2 整体验收仍待。[记录](knowledge/bootstrap-performance/runs/2026-11-20-n2-task-join.md)

## 2026-11-18 Windows N2 多 worker 与 IOCP

已接入已知声明的原生闭包、模块快照、挂起清理和公开 Task 控制。Hua 前端已验顶层 spawn、taskgroup、std.task 和 std.file。1／2／4 原生 worker 用时 95.24／54.60／37.80 ms。128 MiB 文件下阻塞池／IOCP 为 31.35／25.88 ms。最终 C2／C3 逐字节相同，huaBin 已更新。N2.3 仍待 Hua 自举嵌套闭包与更广的原生 Task 数据类型。[证据](knowledge/bootstrap-performance/runs/2026-11-18-n2-windows-workers-iocp.md)

## 2026-11-18 本机 SDK 移植与 N2.3 容器快照

本机已重建并核对 huaBin，仓库外 SDK 及基线 C2/C3 通过。N2.3 的 Slice、定长数组、List 和 Map 参数与结果已通过三路径对照。新版 C2/C3 分别为 192.275／180.494 秒，产物逐字节相同。95 项原生差分、15 项拒绝和 5 项定向 CTest 通过，完整前端扩展语料在 300 秒上限停止。下一切片为闭包和模块环境快照。[记录](knowledge/bootstrap-performance/runs/2026-11-18-n2-container-tasks.md)

2026-11-18 用户确认现阶段以 Hua 自身扩展语法、标准库和产物生成能力为主，逐步收缩 C++ 实现职责。Windows huaBin 已按可搬移 SDK 交付，仓库外样例、缺依赖和 C2/C3 验收通过。[证据](knowledge/bootstrap-performance/runs/2026-11-18-windows-seed-sdk.md)实现、测量与 N2/N3/N4 的次序见[总规划](../docs/设计决策与未决事项.md#hua-owned-toolchain)。标量 async/await 已通过旧种子重建及两代验收。P0 已完成源码标准模块接入与完整阶段归因。C04 是后续性能工作的首要热点。[验收](knowledge/bootstrap-performance/runs/2026-11-18-selfhost-scalar-async.md)

## 2026-11-18 N2.1–N2.2 Windows 原生 Task

原生状态按任务保存，Windows 纤程复用 VM 的等待、定时和收拢协议。固定一个后台计算线程，支持顶层标量函数的 async、spawn、await、sleep、yield 和异步 main。92 项差分、15 项生成前拒绝通过。N1/N2 同步预热循环 52.237／52.161 ms，递归 9.389／9.309 ms。单线程八个 50 ms 等待从串行 510.812 ms 降至并发 77.089 ms。既有 VM 清理输出断言在并行编译下于 N1、N2 均有失败，N2 独立复验通过。N2.3 的数据快照和完整任务合同仍待。见[本轮证据](knowledge/bootstrap-performance/runs/2026-11-18-n2-single-worker.md)。

## 2026-11-18 Windows 跨语言基准

同机比较 Hua 源码 VM、HUAB、原生、AST 以及 Lua、CPython、Java、Go、C++。端到端计入 406 个样本，预热内核计入 80 个样本，校验值一致。AST 在 fib(30) 达到 60 秒限额，首次即终止并跳过后续 AST 项。原生预热递归 8.61 ms，HUAB 103.56 ms；30 万项整数容器原生 27.86 ms／10.8 MiB，HUAB 589.60 ms／58.9 MiB。数据与证据见[基准报告](knowledge/bootstrap-performance/runs/2026-11-18-cross-language-benchmarks.md)。

## 2026-11-18 语言百科基线确认

用户确认“目前已实现的就是确认的”。[语言百科](../docs/语言百科与设计核对.md)已统一 36 章、207 个条目的状态，保留已实现的具体适用范围和全部编号，候选、未实施事项、平台及测试证据分别标注。旧版原文归档。本轮为文档整理，原生发布与自举提速待办见 TODO，各能力的当前证据见百科与相关专题。

## 2026-11-18 性能文档整合

已将原生发布 N2–N5 与自举提速步骤合入[性能改造分析](../docs/VM与自举性能改造分析.md#03-下一步)。11 月 18 日 Windows 数据是最近的完整自身对照，分阶段归因、调用点精确失效和按需投影尚待执行。本轮整理文档，未产生新的编译或性能证据。下方各节保留当时的证据与状态记录。

## 2026-11-18 N1 Windows 两项完成

Windows 本地发布编译器与 VM 编译完整自身分别用时 48.969 和 308.588 秒，HUAB 与 C3 均逐字节相同。已修复动态接口转换和 mut 接收者别名，未定型的字段、索引及部分内建保持明确拒绝。87 项原生/VM 差分与 12 项拒绝检查通过。修复后完整编译器生成的 C++ 逐字节不变。其他平台暂缓。[验收记录](knowledge/bootstrap-performance/runs/2026-11-18-n1-windows-acceptance.md)。

## 当前主线（2026-11-17）：N1 本地后端

perf/vm-register-r1 的基线为 a4eec89。用户已授权实施 N1 性能优先方案。带类型调用和多值降级、标量及部分容器的闭包快照、同步算法回调和热点容器操作均已接入。File 沿用运行时控制块，随机算法由 VM 和本地后端共享。无计步产物通过 132 项标准库与 7 项核心基准的输出对照。 五个慢项的同机复测均快于 VM。 完整自身输入的本地与 VM HUAB 逐字节相同，墙钟 18.51／153.28 秒。

同步路径已有精确数值、固定数组和接口调用保活。N1 本批通过未注解高阶参数、异签名复合值及 mut、函数 Slice 的声明类型检查、绑定接口与索引接收者，以及隐式 File 捕获与 clone 检查的对照。Windows 原生差分 78 项一致，发布矩阵 132 标准库、7 核心与 23 示例通过。现有三个本地性能用例 A/B 变化约 ±1.1%。完整自举留作放行复验。任意未注解值的字段/索引及任意动态接口互转未纳入。见[本轮证据](knowledge/bootstrap-performance/runs/2026-11-17-n1-dynamic-arguments.md)。

短命闭包和同签名间接调用专项已完成。闭包负载 51.512→1.860 ms，堆环境和函数 Slice backing 均降至 0。间接调用 8.394→0.424 ms。真实逃逸保持堆保活。84 项原生差分及发布矩阵通过。见[本轮记录](knowledge/bootstrap-performance/runs/2026-11-17-n1-short-closures-and-calls.md)。

## 当前主线（2026-11-05收尾）：HUA-D038 P1整数/双曲交付

已按用户确认实现24个math接口：add/sub/mul/neg/abs/pow的checked/wrapping/saturating三族，加6个双曲函数。since22/HUAB22，26模块332函数（math53）；三路径128次进程检查/7074行oracle、119原生边界、21项定向CTest通过。边界加法/双曲组合相对手写约1.50/1.54倍。core纯循环首轮0.89x，独立9轮复核1.00x，未复现；其余约0.98–1.04x，原始数据保留。 [本轮记录](knowledge/bootstrap-performance/runs/2026-11-04-p1-math-arithmetic.md)。上一批6接口与性能记录完整保留，当前不据本批比较关闭其旧source字符串布局差异。文本/UTF-8 8接口已按用户定稿W1–W7完成（2026-11-07，since23/HUAB23，26模块340函数；[记录](knowledge/bootstrap-performance/runs/2026-11-07-p1-text-utf8.md)），已推送d835e57。用户2026-11-07要求的剩余六组（34函数，since24–29）也已完成并逐组推送，27模块374函数；P1只剩通用Reader/Writer；全量CTest 97/108，余11项属HUA-D036/D037已知类（[记录](knowledge/bootstrap-performance/runs/2026-11-07-p1-file-bulk.md)）。L0-4仍待selfhost since9–29同步。2026-11-07全量CTest 91/102、C2逐字节不变（见记录）。


## 最新阶段（2026-10-30）：S2-1试验未放行，默认接入撤回

用户授权开始第二阶段。16字节Entry（复杂Value入池）造成Map/真实编译退化；176字节Entry（仅位置入池）65项定向回归通过，但最终7轮ast_pool编译均略慢、中位0.97x，type_rules为1.07x，整体未放行。接入版A07/C04通过（182.38秒）；默认VM源码恢复97ecbc2后重建、16项核心复验及真实编译产物核对通过。Value仍144字节、默认Entry432字节。候选、54项存储检查与接入补丁单独保留，不把试验通过当提速。

详细结果以[性能日志](../docs/VM与自举性能改造分析.md#s2-1-results-20261030)和knowledge/bootstrap-performance/runs/2026-10-30-s2-1.md为准。原始证据只在tests/artifacts/s2-1-20261030；本轮未跑完整自举；用户随后已授权提交并推送，交付状态以Git与远端HEAD核验为准。下方旧“从S2-1开始”已被本次否决结论取代；下一项先细化S2-2非捕获标量类型槽，核对能否真正绕开通用Value/环境处理，不再仅按sizeof假设收益。


## 最新交接（2026-10-29）：第二优先方案已记录，尚未实施

用户要求记录方案并推送，以便另一台电脑继续。唯一实施顺序见[第二优先执行方案](../docs/VM与自举性能改造分析.md#execution-storage-priority2)：S2-1轻量执行栈/稳定位置池 → S2-2类型化局部槽 → S2-3调用帧/逃逸环境 → S2-4通用Value瘦身。下一次明确继续时首先限定S2-1，逐切片放行，不自动全局16字节Value或完整自举。本次仅文档，无新增性能/正确性测试结果。

源码基线9a29cc6，第一优先正确性成果保持；真实编译0.96–1.04x仍未达整体提速目标。新电脑从Git源码重建基线，tests/artifacts及tests/build不随Git。下方旧“下一项待用户选择”由本交接顺序取代；提交/远端交付以Git核验为准。

## 最新阶段（2026-10-29）：值复制第一优先

用户授权先实施结构体/字符串/Result的复制改造。长字符串不可变共享、叶记录字段体写时分离、独占成员move归一化、不可变Result载荷复用已接入；复杂外层/readonly能力投影/已发布字段位置保守处理，Task仍深快照，HUAB/Native ABI保持，Value仍144字节。

63项回归、完整A07/C04（192.57秒，外层600秒硬限）通过；新增2027检查，最终clear布局保留修复后16项核心复验通过。冻结HEAD 776d5f8同工具链新构建基线：结构体约1.13–1.26x，真实编译约0.96–1.04x；申请次数约-7.2%、申请字节约-15.5%，GC扫描仍约+19%。整体提速目标未放行，未重跑完整自举；本次用户已授权提交并推送，实际交付状态以Git及远端HEAD核验为准。广域套件出现30秒宿主前端准备超时后已停止，单独确认旧二进制也超过30秒，保留HUA-D036待办。

正式结果见docs/VM与自举性能改造分析.md本轮条目，过程knowledge/bootstrap-performance/runs/2026-10-29-value-snapshots.md；原始证据tests/artifacts/value-copy-20261029/仅本机。下一项待用户选择：先消除剩余GC/复杂记录复制成本或进入紧凑Value/类型槽与帧；不自动推进后端/网络或扩大语言语义。下方为此前日期记录，2026-10-26清理记录保持。

## 2026-10-30本轮接续

2026-10-30：当前 main@776d5f8 的 C07 正式自身闭环已验收。14模块/291088字节，210.844秒、1281255218步、peak_calls 52，C2 4195418字节、CRC32 3424058752；独立reader、编译器源码移除、生成行为和示例源码移走执行均通过。本轮未改生产源码/预算，未重跑C08或全量CTest，未提交推送。

详见[正式记录](knowledge/bootstrap-performance/runs/2026-10-30-c07-acceptance.md)。


更新2026-10-24。Git：main，HUA-D038切片2已提交推送；提交/推送以 `git log`、`git status` 为准。旧基线67faab1上的诊断与实验另存分支 `bo11-capability-diagnostics-20261023`（已推送，未合入）。

## 一句话

**2026-10-23主线调整**：用户决定暂不推进自举，在优先考虑性能的前提下完善标准库，与成熟语言常用方法基本对齐（HUA-D038）；待办见docs/标准库设计与实现路线.md“当前主线”。已完成L0-3基准框架（perf/stdlib、--suite stdlib）与切片1：strings新增19个、buffer文本4个（since 9，HUAB9），string恒为合法UTF-8确认为语言不变量；切片2（2026-10-24）：std.maps 6个、std.sets 6个（Set即`map[K]bool`的键集合）、list新增9个（since 10，HUAB10），D5查找不复制键实测退化已回退；标准库现为19模块/197函数。

Hua编译器已在Windows上自举并到达代际不动点。2026-10-23 P4-S1（C04摘要轮次按被调用方优先访问）使同机同输入步数-18.7%、墙钟-19.4%，产物不变；另一台机器上完整自举C2 207.8秒、C3 202.8秒，600秒余量约65%。2026-10-23起按用户决定暂停自举线，先做CPython对齐（P1–P4、调用路径与分发循环瘦身已完成；原机对CPython 3.12为2.4–9.7倍，另一台机器对3.14为3.1–9.9倍），下一步见TODO.md与docs/VM与自举性能改造分析.md第9.6节。

## 关键事实（均为本机实测）

| 项 | 数值 | 记录 |
|---|---|---|
| 完整自举（当前源码，P4-S1后） | 另一台机器：C2 207.8秒、C3 202.8秒，1,281,255,218步、peak_calls 52（原机F1源码343.5秒、15.70亿步） | docs/VM与自举性能改造分析.md 第0.2节“P4-S1” |
| 自身产物 | C2=C3逐字节相同，4,195,418字节，CRC32 3424058752，sha256 f73869fa…（P4-S1源码；F1源码为4,171,764字节、CRC32 559473999） | tests/build-selfhost-s1/summary.json（本机，不入Git） |
| 回归 | 原机72项CTest全过；另一台机器P4-S1后71/72，archives_extensions因本机产物长度使一个变异为空操作而失败（不含P4-S1同样失败，HUA-D037）；另11项为已定因的既有问题 | 性能日志“Windows完整CTest回归”“P4-S1” |
| 同机对照 | Hua比CPython 3.12慢约4–10倍，比Lua 5.4慢2.5–27倍 | perf/results/win-reference-stageB.json |
| 剖析（C04阶段） | 值复制约30%、内建约31%、GC约24%（D2前）；分发仅约3% | 性能日志第0.2节“第9节A/B阶段” |

## 本阶段已完成（2026-10-20～22）

1. compiler配置改为600秒墙钟为主、步数上限1000亿。
2. 修正三处Hua C04自检误报，完整自举首次成功、代际不动点（A07用例129→139）。
3. VM热路径：步骤1/2/3a与第9节B阶段（安全点批量、调用去协程、enforce_type快路径、标准库签名、参数向量池、租约控制块复用、内建名驻留与按调用点解析、运算符快路径、`!`+跳转融合按两步计、调用点布局缓存）。
4. D2：GC机制优化（函数引用访问器、回收工作区复用），策略与计数不变。
5. F1：`==`结构相等；C04比较改用`==`，步数-9.5%。
6. 测量工具：HUA_INTERNAL_PROFILE计数与探针--mix、perf/run_bench.py、ab_bench.py、count_bench.py、reference_bench.py（CPython/Lua）、tests/tools/native_profile/。
7. 文档：10份活文档已同步；docs/开发与运行指南.md新增“在另一台电脑接续开发”。
8. P4-S1（2026-10-23，另一台机器）：C04 `analyze` 第2轮起按调用图DFS后序（被调用方优先）访问dirty函数体；C04 134例、195输入报告除3例stats.work外逐字节相同、隔离测试、完整C1→C2→C3不动点通过。

## 在另一台电脑接续

按docs/开发与运行指南.md#resume-on-another-computer：git clone/pull → 准备.tools（llvm-mingw-20260922-ucrt-x86_64、wasmtime-v49.0.2，可复制本机.tools）→ scripts/build.ps1 → 跑74项CTest（archives_extensions为HUA-D037已知失败） → 可选按指南三条命令复现完整自举（约20分钟，C2=C3）。然后读TODO.md与性能日志0.3节开始下一项。

## 唯一下一步

**下一项（用户选择）：** HUA-D038第5步已全部完成（第五组test/log与`io.write_err`，HUAB18，2026-10-24）。P0缺口alg `unique`/`chunk`/`product`也已完成（HUAB19，2026-10-24，已推送f247bdb），P0 11组全部完成。P1 alg `partition`/`zip_with`/`windows`与list `dedup`也已完成（HUAB20，2026-10-25，未提交），P1 alg组完成。下一步由用户选择：其余P1（先写接口提案给用户审）或路线第6步“之后按需求”。不推进自举（用户2026-10-23决定）。

- 已完成（2026-10-24）：切片2（HUAB10）至os exit/平台（HUAB16，7980e6f，均已推送）；第5步第四组std.fs walk/copy（HUAB17，已提交推送）；第五组test/log与io.write_err（HUAB18，8358f22，已推送），结果见同文档“第5步第五组test/log结果”；结果见docs/标准库设计与实现路线.md“第5步第四组fs walk/copy结果”；进度总览见同文档“进度总览（2026-10-24）”。2026-10-24完整三代自举复验通过（gen2=gen3，身份不变）。
- 实施沿用切片验收：先建手写基线→实现→三路径测试→`ab_bench`（可疑项用两份同一base二进制交替复测；疑似退化先用相同源码重建一次）→reference_bench→CTest（archives_extensions为HUA-D037已知失败）→C2逐字节不变（f73869fa…，1,281,255,218步）。
- 经验：宿主“便利”接口不一定快（`CopyFileExW`比手写读写慢）；单项A/B出现双峰时，用去掉一个调用的变体检查是否布局效应（list/06去掉reverse后base与new互换快慢）；小幅一致变慢先与HEAD源码新建对比，再按文件二分（alg P0组定位到注册表项位置）；只在源码运行慢时，用HUAB运行与`main`开头多分配少量数据区分编译后堆状态的布局效应（alg P1组maps/02）；每次调用不要分配大缓冲；Windows深层路径需`\\?\`形式。

## 待用户决定

- GC计数合同：是否允许“无环对象不入环检测”（会改变std.gc.collect()返回计数）。
- Windows分配器（HUA-D035）：是否引入mimalloc等新依赖。
- 性能路线9.5节其余：非原子引用计数与线程边界、寄存器VM/JIT时机。

## 本地维护（2026-10-26）

按用户授权清理16个不再使用的旧产物目录及1个缓存目录，历史原件压缩为16个ZIP；净释放约547.82 MiB。当前tests/build、测试源码、仍被引用冻结基线与安装版Hua保留，前后哈希和轻量CLI检查通过；未重跑自举。归档仅本机、不随Git，完整范围与恢复见[清理记录](knowledge/maintenance/2026-10-26-tests-cleanup.md)。语言/标准库/性能主线与待办不变；本次未提交推送。
