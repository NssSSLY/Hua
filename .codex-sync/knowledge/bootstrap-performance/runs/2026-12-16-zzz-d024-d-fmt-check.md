# D024-D `fmt` 与 `check` 纯 Hua CLI 迁移验收

2026-12-16，Windows x64，`master@1d70ecd` 加本地工作树，未提交推送。

## 改动摘要
1. **`hua fmt` 纯 Hua CLI 化**：将全部参数解析、模式校验（`--check`/`--write`/默认 `--stdout`）、`.hua` 扩展名校验与 `E0004` 帮助输出迁入 [selfhost/format_main.hua](../../../../selfhost/format_main.hua)（`--cli` 协议，同时保留直接 `format.huab -- <mode> <file>` 向后兼容）；[src/main.cpp](../../../../src/main.cpp) 仅保留 SDK 定位、Windows 二进制 stdout 设置与参数转发。
2. **`hua check` 纯 Hua CLI 化**：新增 [selfhost/check_main.hua](../../../../selfhost/check_main.hua)，编译为原生 `huaBin/lib/compiler/hua-check.exe`（由 [src/native_run.hpp](../../../../src/native_run.hpp) `execute_tool` 拉起；`.huab` 归档仍由宿主 `read_huab` 校验；无 `hua-check.exe` 或设置 `HUA_CHECK_BACKEND=host` 时回退宿主）。支持缺失文件/超 16 MiB（`E0001`）、非法 UTF-8（`E1009`）、源码行与 `^` 定位渲染、最多 32 条排序去重多错误与 `W3001` 未使用 Result 警告。
3. **自举前端顺带补齐 5 处与宿主一致的边界**：
   - [selfhost/types.hua](../../../../selfhost/types.hua)：新增 `CheckReport` 与 `W3001` 未使用 Result 警告、`print` 允许 `void` 实参、多错误收集时对未解析名返回 `$diagnostic-dependent`；
   - [selfhost/modules.hua](../../../../selfhost/modules.hua)：导入模块语法错误附加 `note: imported from at ...`、`check_compiler` 收集未定义名后继续进入 `types.check_body`、`pub const` 顶层可见名去 `" pub"` 后缀；
   - [selfhost/type_rules.hua](../../../../selfhost/type_rules.hua)：`task_payload` 补齐 `std.error.Value`、`std.file.IOFailure`、`Json`、`std.regex.Pattern`/`Match`；
   - [selfhost/parser.hua](../../../../selfhost/parser.hua)：支持 `pub const`；
   - [selfhost/generics.hua](../../../../selfhost/generics.hua) + `modules.hua` + `types.hua`：支持 `List<T>{}`（`$specialized`）空列表字面量。
4. **SDK 装配与自检**：[scripts/package-windows-sdk.py](../../../../scripts/package-windows-sdk.py) 与 [selfhost/cli_main.hua](../../../../selfhost/cli_main.hua) 纳入 `src/compiler/check_main.hua` 与 `lib/compiler/hua-check.exe` 校验，重装 `huaBin/`（125 项清单）。

## 实测耗时（Windows x64 `examples/hello.hua`，10 轮首轮/中位数）
- `hua fmt --check`（纯 Hua `format.huab`）：首轮 `62.84 ms`，中位数 `55.52 ms`
- `hua check`（纯 Hua 原生 `hua-check.exe`）：首轮 `60.76 ms`，中位数 `55.80 ms`（对照 C++ 宿主 `18.94 ms`，含子进程启动开销）

## 验证结果
- `huaBin/bin/hua.exe doctor`（无 `HUA_HOME`）：通过（125 项清单含 `hua-check.exe`）。
- `python tests/cli_sdk_info_tests.py huaBin`（含搬迁 `SDK 移动` 下 `fmt`/`check`/`W3001`/多错误/非法参数）：通过。
- `python tests/cli_tests.py huaBin/bin/hua.exe .`：**86/86 CLI 合同检查全部通过**。
- `python tests/tooling_step1_6_tests.py huaBin/bin/hua.exe --sdk huaBin`：通过。
- `python tests/windows_sdk_stdlib_tests.py huaBin`：通过。
- `python tests/step4_pkg_bind_tests.py`（Python + C++ `@repr(C)` + `pub const` + `List<T>{}` + 自举归档）：通过。
- `python tests/tools/sync_stdlib_contract.py --repo . --check --self-test` 与 `python tools/reference/build.py --check`：通过。

## 未覆盖范围与下次可清理目录
- 未验证 Linux x86_64、全量 CTest 与完整编译器两代 `C2 == C3` 不动点。
- 下次任务开始时可清理 `tests/artifacts/d024-d/` 下除 `rollback/` 外的临时构建与缓存目录（`work/`、`cache/`、`pkg_build/`、`new_sdk/`、`test_sdk/`、`fmt_sdk/`）。
