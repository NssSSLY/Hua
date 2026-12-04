# 2026-12-04 · 1.1—1.4 标准库复审

复审针对 `main@b157a66` 加本地 1.4 工作树及已安装 Windows `huaBin`。四阶段五路径回归通过，边界抽查复现正则文本完整性和扫描增长问题、两套原生入口的时间 Task 差异、CLI 缺值误判及字符串空串合同差异。扩展 CTest 19/20，失败项已定位到 Unicode 比较器版本。先由用户选择修复项，再接续 1.5。

[完整复审与验收条件](../knowledge/bootstrap-performance/runs/2026-12-04-step1-1-to-1-4-audit.md)
