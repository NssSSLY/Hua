# 2026-12-05 · 步骤 2.1 Linux 验收准备

- 基线为本地 `main@cd2fada`。2.1 `std.signal` 的实现和 Windows SDK 已随该提交交付。此次调整验收脚本。
- `--sdk` 模式的 Windows 自举验证使用 SDK 的原生归档编译器。Linux 使用仓库随附的 `huaBin/lib/bootstrap/compiler.huab`，由 Linux 宿主 VM 运行并生成应用 HUAB 38。Linux 原生应用仍由已安装的 Linux SDK 构建。
- 真实信号用例在允许父进程发送第二个信号前保存已收到的信号名。验收同时核对信号身份和第二次送达时的默认处理器退出状态。
- Windows 本轮通过 AST、源码 VM、宿主 HUAB、自举 HUAB、独立原生 EXE 五路径，以及 HUAB 37 拒绝、Task 等待取消和真实 Ctrl+Break 处理器恢复。直接启动自举源码的独立探测到达 60 秒上限。改用仓库随附的 HUAB 编译器后，在 Windows 生成了 24,391 字节的 HUAB 38，移除应用源码后运行输出 `std.signal OK`。
- Linux 实跑仍待完成。本机 WSL 查询返回“系统找不到指定的文件”，此次也未找到可用 VMware 客户机。先在可用 Linux 主机配置并安装同版 SDK，再从仓库根目录执行以下命令。验收门槛为五路径行为一致、真实 SIGINT／SIGTERM／SIGHUP 到达和各自的默认处理器恢复。

```bash
python3 tests/signal_step2_1_tests.py "$sdk/bin/hua" --sdk "$sdk"
```

将 `sdk` 设为当前版本 Linux SDK 的绝对安装路径。构建与安装步骤见[开发与运行指南](../../docs/开发与运行指南.md)，先前 Windows 交付见[2.1 记录](../knowledge/bootstrap-performance/runs/2026-12-04-step2-1-signal.md)。
