# 2026-12-05 · 2.2 整批撤回

按用户要求恢复到 2.1 的 main@cd2fada。撤回的范围包括通道公共接口、Task 失败收尾改动、编译器与自举、HUAB 39、专属回归和本地 SDK。2.1 的信号回归脚本及 Linux 验收准备保留；Linux 仍待实机。旧设计、已撤回实现的测试与测量仅保留作历史依据。

本轮核验 Windows SDK 清单中 109 个文件的 SHA-256；宿主拒绝 std.channel（E5001），自举编译器返回类型错误 E8201 且无产物。std.signal 的 AST、VM、宿主/自举无源码 HUAB 38、独立原生 EXE、取消清理及真实 Ctrl+Break 恢复均通过。标准库合同和四个反例通过。重新构建宿主后，Task 与 signal 定向 CTest 5/5 通过；恢复的 SDK 拒绝版本 39 的归档头（E6002）。

[新规划与首项用例](../../docs/标准库设计与实现路线.md#concurrency-replan) · [保留的 2.1 检查点](2026-12-05-step2-1-linux-validation.md)
