# 2026-12-04 · HUA-D044 步骤 1.6 基准运行器与格式化

基线是 Windows x86_64 `main@b157a66` 加本地 1.4、1.5 和 P0–P2 的已有改动。完整接口界限见 [1.6 设计](../designs/2026-12-04-bench-fmt.md)，使用方法见[开发与运行指南](../../../../docs/开发与运行指南.md#基准与代码格式化)。

## 正确性与测量

- 宿主与 Hua 前端接受相同的顶层 `@bench` 合同。5 种非法声明（参数、非 void 返回、async、嵌套、方法）两端均以 E3004 拒绝。普通源码运行、Hua 归档与原生发布只执行原入口。基准测试覆盖筛选、导入隔离、预热与重复计数、失败及预算参数。
- 以普通 VM 的单调时钟采样，排除编译、初始化和最终收尾。文档中的整数求和用例在 Intel Core i5-11300H 本机的一次运行报告 755 ns/op（2 批预热、7 个样本、每批 20 次）。这是报告量纲与可运行性验证。
- 格式化由 Hua 实现，使用自举编译器的语法验证、带注释的词法视图和输出词法复核。源码及 HUAB 入口都已验证。使用 12 个真实源码文件验证幂等，包括 34,129 字节的 `std/toml.hua` 与 52,288 字节的 `selfhost/parser.hua`，单次端到端约 1.711 s、2.698 s。文件只读入，格式化结果写入测试目录。
- 边界回归覆盖中文路径、文本字面量、嵌套注释、BOM、CRLF、语法错误、非法 UTF-8、字节预算、同内容不重写。写回在词法验证通过后才进入同目录临时文件和替换步骤。
- 扩展 `selfhost_lexer` 用例在本轮外设 90 秒总上限触发超时，停止了同组后续扩展测试。该脚本包含 134 个夹具，每个夹具启动 C++ 参考、AST 解释器、源码 VM 和归档 VM 共 536 次进程，另有一次归档构建。改按 4 个与本次变更直接相关的注释和换行夹具逐路径验证，16/16 一致。每次运行 0.017–0.330 秒，源码两路径约 0.3 秒／次。抽样支持累计源码加载与执行占用接近 90 秒预算，完整组的最后进度未确认。

## SDK

原生生成器重建 494.102 秒，其中 C++ 编译 449.546 秒、Hua 生成 41.852 秒，编译 15 个翻译单元。原生归档编译器重建 109.174 秒，实际编译 5 个翻译单元。两项均在各自的 600 秒监督时间内完成。Windows SDK 提供 `src/compiler/format_main.hua` 和预编译 `lib/compiler/format.huab`。 Windows 候选 SDK 对 1.6 全部回归通过，1.5 配置五路径复验通过。同步本地 `huaBin` 17 项，复核 SDK 109 项和工具链 5,043 项字节数与 SHA-256。最终清单 SHA-256 为 `e5ce9e6dd7b266aedaa2ac0f8a375699221412e515ec07e2ca20b239e5ba624e`。清除 `HUA_HOME` 后，通过实际安装验证 `fmt` 和 `bench`。安装后的 Hua 字节码种子编译 `@bench` 示例耗时 0.223 秒，产物通过归档检查。定向 CTest 6/6（frontend、test_log、cli_step1_4、config_step1_5、tooling_step1_6、stdlib_contract），另测 semantics_runtime 通过，标准库合同 4 个负向反例通过。Linux 实机验收继续暂停。

```powershell
python tests/tooling_step1_6_tests.py huaBin/bin/hua.exe --sdk huaBin
python tests/tools/sync_stdlib_contract.py --check --self-test
```
