# 下一项

- **P0 · D024-B1**　先修 F15 多目标赋值遇 `?` 的提交次序，再修 F24/F26 的延迟内建调用。补正常、异常和 Task 清理，移除相应已知差异并严格复验。详见[验收顺序](../docs/设计决策与未决事项.md#selfhost-coverage)。
- **条件 P0 · D038/D039**　用户确认异机 2.3、3.1、3.2 已完成。本轮未合流，到达后优先核对 HUAB 39、标准库清单、错误、流接口和 SDK，避免重复实现。
- **P1 · D024-D**　下一切片对照 `run`，保留默认宿主直至达到切换条件。在 Windows 用[入口](../tests/cli_frontend_tests.py)、[格式化](../tests/cli_fmt_tests.py)、[检查](../tests/cli_check_tests.py)和[构建对照](../tests/cli_build_tests.py)复验原生路径、标准流、NTFS 指纹、发布驱动与 SDK 产物。
- [后续实施顺序与验收](../docs/设计决策与未决事项.md#review-priority) · [全部待办](../docs/设计决策与未决事项.md#design-backlog)
