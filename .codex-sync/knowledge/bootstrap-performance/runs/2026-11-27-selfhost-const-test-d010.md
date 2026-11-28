# 2026-11-27 `selfhost/` 编译期 `const` 折叠、`@test`/属性与 `HUA-D010` 警告清零验收

## 1. 任务与基线

- **基线**：`main@0c2afec`（Windows x64，llvm-mingw Clang 23.1.2）。
- **目标**：
  1. 落地 `selfhost/` 编译期 `const` 折叠（替换原 `E8201` 拒绝）。
  2. 落地 `selfhost/` 全部 6 项语言属性（`@deprecated("...")`、`@doc("...")`、`@inline`、`@noinline`、`@entry`、`@test`）解析与 `@test` 语义核验，打通 `hua test` 与四路径编译。
  3. 清理 `HUA-D010` 枚举/布尔穷尽 `match` 在 Clang 下的 `-Wreturn-type` 警告。
  4. 按用户安排将 `HUA-D036` 与 `HUA-D037` 列入后续待办。

## 2. 核心代码改动

- `selfhost/parser.hua`：扩展模式移除对 `@` 的排除，新增 `attributed_statement()` 与 `hex_attr()`，按 `src/parser.cpp` 规则支持 6 项属性、参数校验、重复/互斥（`@inline` + `@noinline`）及作用目标检查（`E2002`）。
- `selfhost/types.hua`：
  - 引入 `std.json`、`std.math`，新增 `ConstValue`、`Model.constants`/`Model.const_nodes` 与编译期求值器 `eval_const()`，支持标量字面量、前序 `const` 引用、一元（`+ - ! ~`）、二元（短路 `&&`/`||`、字符串拼接/比较、整数/浮点 `+ - * / // % ** & | ^ << >> == != < <= > >=`），并对齐宿主错误码：溢出 `E4002`、除零 `E4004`、负整数幂与移位越界 `E4005`、非常量初值 `E3007`。
  - 在顶层声明与局部 `Function` 核验中补齐 `@test` 语义规则：仅限顶层、无参、非 `async`、返回 `void` 或 `Result<void, E>`（违反报 `E3004`）。
- `selfhost/lowering.hua`：将 `Const` 降级为带有折叠后字面量节点（含负值一元 `-`）的 `Let`，使 `bytecode.hua`/`archive.hua`/`native_cpp.hua` 直接发射编译期常量，无运行时折叠开销。
- `selfhost/native_cpp.hua`：
  - 在 `match_statement()` 中追踪 `has_wildcard`；对无通配符的穷尽枚举与 `bool` `match`，追加 `else{hn::fail(<loc>,"invalid match discriminant","E4001");}`（`hn::fail` 在 `native_rt.hpp`/`native_scalar.hpp` 中为 `[[noreturn]]`），彻底消除 Clang `-Wreturn-type`。
  - 同步补齐原生后端的一元 `~` 与浮点 `**` 生成。
- `tests/selfhost_const_test_attr_tests.py`：新增四路径差分（`const` 折叠、全部属性 + `hua test`、穷尽枚举/布尔 `match`）、`-Wreturn-type -Werror=return-type` 编译门禁及 13 项宿主/自举负向诊断对照测试套件。

## 3. 16 模块代际不动点与 `huaBin/` 重装配

使用 `python tests/tools/build_step1_huabin.py --work-dir tests/artifacts/selfhost-const-attr-huabin-20261127-final` 重建并同步官方 `huaBin/`：

| 指标 | 实测结果 |
|---|---|
| `G1 == G2` PE SHA-256 | `abaa642463f06750a1cef43bca7083087398fa5a464403f0faf45a010919e348`（一致；G1 `161.517s`，G2 `9.350s`） |
| `G1 == G2` 生成 C++ SHA-256 | `ffbccc3a099ba4de3fd17904e5d51fc7687567b5f7b17d1623d79145fdbcec42`（一致；`8.795s` / `8.674s`） |
| `A2` (`hua-archive.exe`) SHA-256 | `48db9134529df787cca2985a9087aab77f53d9df25bca857870ad8d74ec201f0`（`29.669s`） |
| `C2 == C3` HUAB SHA-256 | `d1ccd905f5c5c39ccf283ddecaf8b7c6efa7f10daf90f7e5318bb8c4be63e1da`（逐字节一致） |
| 自身 HUAB 规格 | `6,746,020` 字节，`100,911` 指令，`format 17`，`CRC32 3044214245` |
| `C2`（原生） / `C3`（VM）耗时与步数 | `C2 9.424s`；`C3 93.120s`、`873,558,023` 步、`peak_calls 53` |

## 4. 验收结果

1. **新增综合验收**（`python tests/selfhost_const_test_attr_tests.py --sdk huaBin`）：**通过（`5.18s`）**——涵盖 `const_folding_all`、`attributes_and_test`（含 `hua test`）、`d010_exhaustive_match`（四路径 + `-Werror=return-type`）及 13 项负向诊断双端一致。
2. **完整 13.3 MiB 自举生成器 `-Werror=return-type` 零警告检查**：对 `tests/artifacts/selfhost-const-attr-huabin-20261127-final/g2-self.cpp` 执行 `clang++ -std=c++20 -O2 -DNDEBUG -Wreturn-type -Werror=return-type -fsyntax-only`，**0 警告通过（`FINAL_ZERO_WARN=OK`）**。
3. **既有回归**：
   - `python tests/selfhost_methods_interface_generics_tests.py --sdk huaBin`：**通过（`3.72s`）**。
   - `python tests/step5_direction_a_tests.py --sdk huaBin`：**通过（`3.38s`）**。
   - `module_contract` 与 `stdlib_contract` CTest：**通过**（`archives_extensions` 仍属既有 `HUA-D037`，按计划后置）。
