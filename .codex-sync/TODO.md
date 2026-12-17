# 合并后待办

1. **P0 · D038/D039 统一发行**。用同一源码重新生成 bootstrap、归档器、生成器、检查器、宿主、库与 PCH，打包到独立目录。验证 15 个源码模块和完整清单，仓库外复验后替换随仓 SDK。核对 Linux SDK 与 Windows 安装版。
2. **P0 · HUAB 兼容与回归**。合并宿主同时读取两条旧线的 39 样本（DNS、File/TCP 移交），验证缺失能力的旧宿主执行前拒绝。复验 40 降级、流错误、DNS 取消、路由与资源移交，补自举和原生对照。
3. **P1 · D024-D/D034**。先修复绑定包 List<NativeHandle>{} 的 C05 降级并复验普通 build。区分正式 CLI 和 HUA_BUILD_CLI_PREVIEW，复跑 fmt/check/build/release、代际一致性，再推进 run、test、pkg 和 release 迁移。
4. **P1 · D012/D002，3.3**。保留已有 std.router。补 HTTP 请求体流与升级交接、Form/Multipart/Cookie、UDP、WebSocket。用容量 1 的池验证取消、归还和子句柄，按需求评估通道及 HTTP 连接池。
5. **P1 · D022/D047，3.4**。复核 ABI v2.1 借用期限和 NativeHandle 移交边界，先做 SQLite 单连接、游标和事务，再做池、PostgreSQL 与 MySQL。
6. **D039 后续**。验证按清单发现标准模块，再推进源码树统一、SDK 自建、Runtime/SDK/Native Tools 拆分。

[合并检查](checkpoints/2026-12-18-main-master.md) · [设计待办](../docs/设计决策与未决事项.md#design-backlog)
