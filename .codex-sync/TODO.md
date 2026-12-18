# 合并后待办

1. **P0 · 剩余验证**。补可控阻塞解析场景下 DNS 取消与池回收。Linux 合并版实机验收仍暂停。系统安装与随仓 SDK 独立，用户安装尚未升级。
2. **P0 · D024-D/D034**。先修复 List 字面量解析与 C05 降级，验收六路径、默认 build 和绑定包。随后细化 A07 方法写效果、差分矩阵和 CLI。见[完整设计](knowledge/bootstrap-performance/designs/2026-12-18-d024-d-d034.md)。
3. **P1 · D012/D002，3.3**。保留已有 std.router。补 HTTP 请求体流与升级交接、Form/Multipart/Cookie、UDP、WebSocket。用容量 1 的池验证取消、归还和子句柄，按需求评估通道及 HTTP 连接池。
4. **P1 · D022/D047，3.4**。复核 ABI v2.1 借用期限和 NativeHandle 移交边界，先做 SQLite 单连接、游标和事务，再做池、PostgreSQL 与 MySQL。
5. **D039 后续**。定位长构建中可信缓存 E8204 的具体指纹差异。验证按清单发现标准模块，再推进源码树统一、SDK 自建、Runtime/SDK/Native Tools 拆分。

[合并检查](checkpoints/2026-12-18-main-master.md) · [设计待办](../docs/设计决策与未决事项.md#design-backlog)
