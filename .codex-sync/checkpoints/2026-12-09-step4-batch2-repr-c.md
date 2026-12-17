# 检查点：2026-12-09 模块组 4 第 1、2 批（ABI 批量切片、`--add`、`@repr(C)`）

- **Git**：分支 `master`，`HEAD = origin/master@85a74de`；第 1、2 批改动均未提交（用户未下达提交/推送指令）；`main@1d35244` 未动。
- **完成**：
  1. 第 1 批：`slice_copy_ints`/`slice_copy_floats`（`HUA_API_HAS_BULK_SLICE`）、`NativeCall::get` O(1) 查找、`packages/python` 模块/可调用缓存、`hua pkg bind --add [--project]`。
  2. 第 2 批：`@repr(C)` 结构体（[c_layout.cpp](../../src/c_layout.cpp)、parser/sema/runtime/archive/module/lsp）、Native ABI `CStruct` + `cstruct_read`/`cstruct_new`、`hua pkg bind cpp` 自动 POD 结构、`selfhost/` 与 `stdlib_manifest.json` 同步。HUAB 版本未递增（format 30 + `repr_c` 标记）。
- **验证**：`python tests/step4_pkg_bind_tests.py` 全过（含自举编译器 `@repr(C)` HUAB 执行 `16 8 9 123456789`）；CTest `semantics_runtime`/`record_layout`/`archives_extensions`/`vm_modules`/`lsp_protocol`/`frontend`/`cli_contract`/`binary_collections`/`struct_cow` 通过。
- **未决**：`stdlib_contract` 因 `huaBin/src/compiler/` 未重装配报 SDK 漂移（需用户决定何时重装配 `huaBin`，建议待与 `iede` 改动合流后一次完成）；Linux 未验；`--release` 原生后端未接 `cstruct_*`；`hua_operand_stack_tests` 缺实验头文件为既有问题。
- **合流注意**：`iede` 电脑 2.3/3.x 同样修改 `parser.cpp`/`sema.cpp`/`selfhost/`/`stdlib_manifest.json`，合流时需重跑 `sync_stdlib_contract.py --write`、复核 HUAB 版本表与 `step4_pkg_bind`。
