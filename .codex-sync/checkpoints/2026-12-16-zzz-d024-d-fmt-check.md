# 2026-12-16 · D024-D `fmt` 与 `check` 纯 Hua CLI 迁移

- **基线**：`master@1d70ecd` 加本地工作树，Windows x64 已同步 `huaBin/`（125 项清单），未提交推送。
- **交付**：`hua fmt` CLI 解析全部迁入 `selfhost/format_main.hua`；新增 `selfhost/check_main.hua` 编译为 `huaBin/lib/compiler/hua-check.exe` 接管默认 `.hua` 检查（支持 `W3001`、32 条排序多错误、源码行与 `^` 定位、`note: imported from`、`E0001`/`E1009`；`.huab` 保持宿主 `read_huab`）；顺带补齐自举前端 `pub const`、`List<T>{}`、`task_payload` 不可变值与 `print(void)`。
- **验收**：`hua doctor`、`cli_sdk_info_tests.py`、`cli_tests.py`（86/86）、`tooling_step1_6_tests.py`、`windows_sdk_stdlib_tests.py`、`step4_pkg_bind_tests.py`、`sync_stdlib_contract.py --check --self-test`、`reference/build.py --check` 全部通过。详见[验收记录](../knowledge/bootstrap-performance/runs/2026-12-16-zzz-d024-d-fmt-check.md)。
- **未验与清理**：未验 Linux、全量 CTest 与 `C2 == C3`；下次任务可清理 `tests/artifacts/d024-d/{work,cache,pkg_build,new_sdk,test_sdk,fmt_sdk}`（保留 `rollback/`）。
- **下一项**：`P1 · D024-D` 依次推进 `build`、`run`、`test`、`pkg`、`release`（异机 2.3/3.1/3.2 到达时优先 `P0 · D038/D039`）。
