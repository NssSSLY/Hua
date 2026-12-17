# Hua · 项目地图

目标是可靠的静态类型语言、可用的标准库和能由 Hua 自身扩展的工具链。可独立测试的前端和库逻辑优先迁往 Hua，再推进机器码生成、运行时、GC 和 VM。

- `src/`、`include/hua/` 为 C++20 宿主。Hua 编译器在 `selfhost/`，归档入口 `archive_main.hua`，原生生成入口 `native_main.hua`，发布驱动 `release_main.hua`，内嵌 CLI 入口 `cli_main.hua`。
- `std/` 放 Hua 标准库，`selfhost/stdlib_manifest.json` 定义内建合同，`packages/` 放可选扩展。`huaBin/` 是可分发 SDK，变更从源码生成，核对清单与安装版。
- [进度](../docs/项目概览与进度.md) · [任务排序](../docs/设计决策与未决事项.md#review-priority) · [合同导航](../docs/文档目录.md) · [跨机接续](../docs/开发与运行指南.md#resume-on-another-computer)
