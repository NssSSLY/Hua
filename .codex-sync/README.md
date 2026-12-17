# Hua 交接记录

首次安装参见[工具说明](../tools/codex-sync/README.md)。在 Hua 根目录核对 `git status -sb`、`git log -1 --oneline`。本仓库启用了 `compact_context`。运行 `.\tools\codex-sync\codex-sync.ps1 resume` 读取当前快照和最新检查点，跳过历史 JSONL，工作区超过 12 项仅显示数量。旧版工具可用以下 PowerShell 命令代替。

```powershell
Get-Content -Encoding utf8 .codex-sync/PROJECT_CONTEXT.md,.codex-sync/DECISIONS.md,.codex-sync/CURRENT_STATE.md,.codex-sync/TODO.md
Get-ChildItem .codex-sync/checkpoints/*.md | Sort-Object Name | Select-Object -Last 1 | Get-Content -Encoding utf8
```

建议接手提示词为「读取 Hua 四份上下文与最新检查点，核对 Git、当前代码和任务合同。按我指定的编号执行，保留已有改动，给出本轮实测、未覆盖项和下一优先级。」

| 文件 | 写入时机与内容 |
|---|---|
| PROJECT_CONTEXT | 目标、目录或权威入口改变时更新 |
| DECISIONS | 只收录仍生效的跨任务约束，细节链接到合同 |
| CURRENT_STATE | 覆盖为一份当前能力、环境、限制和最新检查点 |
| TODO | 替换为下一项、条件优先项和设计清单链接，完成即移出 |
| checkpoints | 每阶段新建一份短记录，文件名按日期和同日先后可排序。写任务、基线、结果、证据、未验范围和下一项。确认按名称排序能选中最新文件 |

四份正文合计建议不超过 3000 汉字。每条事实只在一处详写。旧测试注明来源，不粘贴整份 Git 状态。需要复现实验时将输入、命令、失败及数据放入[过程索引](knowledge/bootstrap-performance/INDEX.md)所指的 runs，原始日志仅本地保留。历史记录按需检索，不作为当前任务指令。仓库版 checkpoint 把详细 Git 证据留在 JSON，Markdown 只放目标、结论、决定、待办和阻塞。不会自动追加到长期文件，需按上表更新。旧版工具自动追加后要清理重复项。

[精简前原文](knowledge/planning/2026-12-13-context/originals/)仅供追溯。保持本项目 project_id，跨机同步只走经授权的 Git 提交。
