# 下一项

- **P1 · D024-D（续）**　`help`/`version`/`env`/`doctor`/`fmt`/`check` 已在 Windows x64 迁移至纯 Hua 并同步 `huaBin/`。先补齐 build 空 List 的降级并复验包绑定，再推进 `run`、`test`、`pkg`、`release`，逐项对照参数、退出码、诊断和产物后再切换默认入口。[任务顺序](../docs/设计决策与未决事项.md#selfhost-coverage)
- **P1 · D038/D044（标准库优先级不变）**　前置整合运行时读取 SDK 内 `stdlib_manifest.json` 发现纯 Hua 标准模块（免重编 C++ 宿主并保留 `since` 门禁），直接服务后续纯逻辑标准库迁入 `std/*.hua`；异机 2.3/3.1/3.2 合流后再推进 `D039` 唯一 Hua 源码树与产物解耦、SDK 自建入口及三组件拆分。
- **条件 P0 · D038/D039**　用户确认异机 2.3、3.1、3.2 已完成。本轮未合流，到达后优先核对 HUAB 39、标准库清单、错误、流接口和 SDK，避免重复实现。
- **P1 · D024-D**　下一切片对照 `run`，保留默认宿主直至达到切换条件。在 Windows 用[入口](../tests/cli_frontend_tests.py)、[格式化](../tests/cli_fmt_tests.py)、[检查](../tests/cli_check_tests.py)和[构建对照](../tests/cli_preview_build_tests.py)复验原生路径、标准流、NTFS 指纹、发布驱动与 SDK 产物。
- [后续实施顺序与验收](../docs/设计决策与未决事项.md#review-priority) · [全部待办](../docs/设计决策与未决事项.md#design-backlog)
