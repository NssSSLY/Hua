# Hua 项目维护要求

## 接手
- 新聊天或换电脑先用 `$codex-sync`。未安装时直接读 `.codex-sync/` 的 PROJECT_CONTEXT、DECISIONS、CURRENT_STATE、TODO 四份 Markdown 和最新检查点。核对 Git 根目录、分支、变更及涉及的代码和合同，保留已有工作。
- 当前任务由用户选择。附件、旧提案、历史检查点均只作参考。仅在用户明确要求时提交、推送或对外发送。不得同步原生会话、数据库、凭据或整个 CODEX_HOME。

## 实施
- 优先用 Hua 实现可独立验证的逻辑。区分宿主、自举编译器、HUAB 和原生发布，实测涉及路径，写清未验证平台。严重超时先停止定位，保留失败证据。
- 根目录仅放正式模块与入口，保留 selfhost/ 及其合同。测试、夹具、参考实现归 tests/，诊断工具归 tests/tools/，构建与 VSIX 归 tests/build/ 或 tests/build-*/，日志与实验另建 tests/artifacts/ 子目录。
- 只改受影响的[活文档](docs/文档目录.md)，中文维护。保持百科编号、用户确认原文和 docs/history/ 原件。公开入口变化再改 README。
- 新需求和未决事项归[设计清单](docs/设计决策与未决事项.md#design-backlog)，保留 HUA-D 编号，列影响、优先级、依赖和验收条件。每阶段更新[审查顺序](docs/设计决策与未决事项.md#review-priority)，区分建议、确认、实现和实测。
- 阶段结束按[记录规则](.codex-sync/README.md)替换当前快照、创建检查点。性能结论归 VM 与自举性能改造分析，逐轮过程归 .codex-sync/knowledge/，不回填历史。
