# 2026-12-18 · Windows x64 统一发行实测

基线 main@d215329，含该次合并后的工作树修订。Windows x64 Release、LLVM-MinGW Clang 23.1.2、Wasmtime 开启、预览 CLI 关闭。按[设计](../designs/2026-12-18-windows-unified-sdk.md)执行。原始日志在 tests/artifacts/p0-win-1218.log 和 tests/artifacts/p0-sdk-1218，最终验收以 delivery/、final-proof.json 和 installed-ctest.log 为准。构建与检查部分并行，时间仅用于复现。

## 生成和回退

首次以可信缓存和发布驱动构建 G1，193.921 秒后返回 E8204 tool inputs changed during build，未发布。5,174 个文件内容散列复核一致，路由小程序同环境使用 PCH 成功，未定位变化的 NTFS 指纹字段。保留生产驱动的拒绝逻辑。引导改为每代独立工作目录、Hua emit-release、包内 Clang 按 6 个并发单元上限编译、按原序链接，单次预算 600 秒。完整输入清单和 PCH 依赖分开核对。新打包工具不删除旧工作目录或自动覆盖 huaBin。

| 对照 | 实测结果 |
|---|---|
| 同一 native_main 入口 | G1、G2 均 15 单元，68.501、69.201 秒。EXE SHA-256 同为 `73cb6c47910b5fc90255b0092fdb8d254f687382011b0842a0289140afb04fe3`。对仓库相同源码生成 C++ 的 SHA-256 同为 `f37860f2f50d28f098636abd6087611ea2df9211846296ccd39e38e54031add9`。 |
| G2 生成其他工具 | 归档器 18 单元 67.807 秒。检查器 14 单元 63.928 秒，补 CLI 帮助后重建 64.786 秒，最终 SHA-256 `955cd665a5bb20601a8e536936d1df104296b4bd64d537833e785d164899541b`。 |
| 同一 archive_main 入口 | 原生归档器生成 C2 用时 23.681 秒，VM 运行 C2 生成 C3 用时 128.521 秒、989,234,390 步、调用峰值 72。分别通过 check，格式 35、7,745,284 字节，SHA-256 同为 `05b1158e15f6572b23a73a65aef115a6b6dc9268701392a921df1bb39d1eb50d`。 |

## 候选差异和修复

- 初版 fmt 和 check 的参数错误帮助均缺 gen json。补齐后重新生成格式化归档和原生检查器。核对 G1、G2、A2 编译回执的输入不受修订影响。原始 summary.json 的检查器与根清单属于首版。
- 自举在压缩缓冲后和循环体内将字段读写权限保守收窄。合并唯一的 compact 调用，将单次写出提取为 flush_once。把读取器复制到临时局部会使短读结果从 alpha 变成 alala，已弃用。第二版 AST、VM、宿主 HUAB、C1、原生归档器通过，独立 EXE 仍报 E3003。用户确认 new_reader 明确要求 src mut ByteReader。新版六路径通过，宿主和自举拒绝只读实参且不产生文件。
- 旧测试遗漏 Windows 系统库 WS2_32.dll，已按实际链接依赖补白名单。网络测试用 UTF-8 读取含中文的发布回执，显式选择宿主归档路径。手册生成从仓库清单取源码，修复缺少 fs.temp_dir 说明及旧 SDK 循环依赖。生成 724 条，源码和内建的 std.result 共用模块名。
- RC3 及补齐离线手册后的最终目录均完成独立验收。重装配时手册、PCH 及其索引、标量对象变化。931 个 PCH 依赖散列相同，标量对象仅 COFF 时间戳变化。最终 ZIP 逐一核对全部 5,175 个条目，含根清单。

## 最终交付

根清单 SHA-256 `927c444ae01a2ff654a4d44f514c4dbfc56d1f0800c0425e8e4772af929450b2`。ZIP 147,312,660 字节，SHA-256 `9d6472d05522db4806e19d0853dedd003ddb3f85bf0e42e5b9a5859baefd6938`。先保存旧目录再同卷切换。没有改动系统安装。

- 仓库外完整发行、中文空格路径、原生编译与错误保护通过。11 组检查全部通过。两条旧线原宿主生成 DNS 和 File、TCP 归档，各自原宿主与合并宿主运行一致，对侧旧宿主执行前拒绝，39 降到 38 及 40 降到 39 均拒绝。
- 路由 24/24，缓冲读写、JSON 扩展及并发 HTTP 回环各 6 路。IP 和 DNS 各 5 路。文件逐层归还、TCP 归还与超时清退通过。任务组失败清理三路 40/42/46 ms。实际 DNS 阻塞取消与池回收仍待专测。
- 切换后 doctor、清单 5,174 项和标准库反例 6/6 通过，CTest 8/8（tcp_socket、p2_network、register_vm、task_runtime、signal_step2_1、net_step2_3、stage1_io_json、stdlib_contract）。未执行全量回归、Linux 或用户级安装升级。[复现](../../../../docs/开发与运行指南.md#Windows-完整-SDK-的统一重建)
