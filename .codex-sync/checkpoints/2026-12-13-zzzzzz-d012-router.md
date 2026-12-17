# D012 / 3.3 · 纯 Hua 路由和中间件

2026-12-13，Windows x64，`master@1d70ecd`，保留已有 B1/B2/C 与 D006/D016 的工作树改动，未提交或推送。

- [std.router](../../docs/标准库与内建接口.md#router) 编译路由表和中间件链，提供内存及 std.http 请求适配。修复自举异步参数错误拒绝共享接入端的问题。保留连接、监听器所有者和任务返回值限制。
- 仓库 SDK 121 项校验。新增 4 例 24 项严格通过，复验 9 例 54 项，另测六路径并发 HTTP 回环与 Task 正反例。自举 HUAB 和原生工具代际一致。未跑全量矩阵、全量 CTest、Linux 或 macOS。见[复现记录](../knowledge/bootstrap-performance/runs/2026-12-13-zzzzzz-d012-router.md)。
- 下一项 P1 D024-D，先迁移 help 和 version。异机 2.3、3.1、3.2 合流后先按 D038/D039 复验。3.3 后续表单、Cookie、WebSocket、UDP、客户端池保留在路线中。
