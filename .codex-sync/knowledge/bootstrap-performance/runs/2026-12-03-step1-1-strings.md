# 步骤 1.1 `std.strings` 深化验收（2026-12-03）

- **基线**：`main@d501c71`（Windows x86_64）。
- **改动**：
  - `selfhost/stdlib_manifest.json` 新增 16 项 `std.strings` 函数（`since 35`），经 `tests/tools/sync_stdlib_contract.py --write` 同步生成 `selfhost/{catalog,signatures,archive,native_cpp}.hua`。
  - `src/archive.cpp` 支持 HUAB 格式 35；`src/stdlib.cpp` 登记 16 项声明；`src/text_stdlib.cpp` 实现 `cut`/`cut_last`、`strip_prefix`/`strip_suffix`、`rsplit`/`rsplit_n`、`splitlines`、`trim_chars`/`trim_start_chars`/`trim_end_chars`、`is_blank`/`is_ascii`/`is_ascii_digit`/`is_ascii_alpha`/`is_ascii_alnum`、`reverse_runes`。
  - 修复 `src/runtime_abi.cpp` 中 `hua_rt_monotonic_ns()` 未与 `hua::monotonic_now_ns({})` 共享进程相对原点导致的 `release_main.hua` 600 秒构建预算误判问题。
- **验收结果**：
  - 新增 `tests/strings_step1_1_tests.py`：在 `huaBin/` 上通过 **5 路径差分**（`interpret` AST、`run` Register VM、Host HUAB 35、Selfhost `hua-archive.exe` HUAB 35、`run --release` 原生）。
  - SDK 重装配与不动点：重建 `hua-generator.exe`（`0e9151be...`）与 `hua-archive.exe`（`a1b296d3...`），`seed == native C2`（`58f2b4ff5857ca7dd4b708f44624f01ba07462bfd08ac35b7c477225c52b4a0e`，`52.70 s`），已同步 12 文件至 `huaBin/` 且 103 项 `manifest.json` 哈希全过。
  - CTest `register_vm`（`11.15 s`）与 `stdlib_contract`（`0.68 s`）2/2 通过。
- **下一步**：步骤 1.2（`std.regex` 分组捕获、命名组、替换反向引用、切分、标志位与 `escape`）。
