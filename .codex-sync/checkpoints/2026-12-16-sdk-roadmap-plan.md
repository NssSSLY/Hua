# 2026-12-16 · SDK 源码树收敛与待办整合规划

- **基线**：`master@1d70ecd`（含本地 12-13/12-14 未提交改动；本次仅更新规划文档，未改源码、未运行测试、未提交/推送）。
- **结论与决策**：确认将 Hua 自身编译器、纯 Hua 标准库、CLI 工具、API 合同与文档逐步收敛为唯一 Hua 源码树，构建产物与可选 Native Tools（~311 MiB LLVM）不混入源码树；C++ 宿主作为过渡期底座按阶段 1→3 收缩退役；不压缩任何标准库待办优先级。
- **融合落点**：`D024-D` 并入 `env`/`doctor`、`HUA_HOME` 自动推断与 `doc/Hua参考手册.html` 随包；`D038/D044` 前置整合运行时读取 SDK 内 `stdlib_manifest.json`（免重编 C++ 宿主并保留 `since` 门禁）；`D039/D034` 在异机 2.3/3.1/3.2 合流后执行目录收敛、`hua sdk rebuild/verify/install` 与三组件拆分。
- **证据与文档**：[设计决策与未决事项](../../docs/设计决策与未决事项.md#selfhost-coverage) · [详细方案](../knowledge/bootstrap-performance/designs/2026-12-16-sdk-source-tree-and-roadmap-plan.md) · [TODO](../TODO.md)。
- **下一项**：`P1 · D024-D`（或异机 2.3/3.1/3.2 到达时优先 `P0 · D038/D039` 合流）。
