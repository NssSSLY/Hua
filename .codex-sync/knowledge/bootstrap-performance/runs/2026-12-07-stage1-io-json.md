# 2026-12-07 阶段 1（步骤 3.1 I/O & 文件系统 + 步骤 3.2 JSON 深化）双端验收记录

- **设计依据**：[2026-12-07-group3-io-json-net-sql-design.md](../designs/2026-12-07-group3-io-json-net-sql-design.md)（v2 修订版）
- **环境**：Windows 11 x64（Clang 23.1.2 / Ninja 1.13.2）+ Ubuntu Linux x86_64（`192.168.1.191`，Linux 7.0 / Clang 18.1.3，零 Wasmtime 便携 SDK）

## 1. 交付摘要

1. **3.1-A C++ 薄原语（`since 40 / HUAB 40`）**：
   - `std.stream.copy_n(dst, src, n, buf_size)`（[`src/stream_stdlib.cpp`](../../../../src/stream_stdlib.cpp)）：最多复制 `n` 字节，提前 EOF 返回实际字节数，绝不探测第 `n+1` 字节。
   - `std.fs.temp_dir(parent, prefix)`（[`src/filesystem_stdlib.cpp`](../../../../src/filesystem_stdlib.cpp)）：Windows `CreateDirectoryW` / POSIX `mkdir(..., 0700)` 排他唯一创建。
   - 同步 `src/archive.cpp`（max format 40）与 `selfhost/stdlib_manifest.json`（36 内建模块 492 函数 + 11 纯 Hua SDK 模块），经 `sync_stdlib_contract.py --write` 同步全部自举表。
2. **3.1-B 纯 Hua SDK 模块**：
   - [`std/bufio.hua`](../../../../std/bufio.hua)：`ByteReader` / `ByteWriter` 接口、`StreamReader` / `StreamWriter` 适配器、`BufReader`（`peek` 独立副本、`read_until`、`read_line`）与 `BufWriter`（`flush() Result<void, error.Value>`，部分写错误后重试仅写剩余字节）。
   - [`std/fsx.hua`](../../../../std/fsx.hua)：Level 1 原子可见性写回 `atomic_write_bytes` / `atomic_write_text`（同目录 `temp_file` + `replace` + 失败清理，明确不承诺断电持久）与线性时间无回溯 `glob`（支持 `*`/`?`/`**`/`[a-z]`，不跟随符号链接）。
3. **3.2-A 纯 Hua SDK 模块 [`std/jsonx.hua`](../../../../std/jsonx.hua)**：
   - RFC 6901 `pointer_get`/`pointer_set`/`pointer_remove`（空串=根、区分缺失 `nil` 与 JSON `null`、不自动建父节点、拒绝删根）；
   - 严格不吞错配置读取 `get_{string,int,float,bool}_or`（仅缺失/JSON `null` 用默认值，非法指针/类型错返回 `Err`）与 `get_*_opt`；
   - RFC 7396 `merge_patch`（顶层 `null` 替换整个文档，对象成员 `null` 删除键）与结构化 `diff`。
4. **3.2-B `hua gen json` 语义模型代码生成器（[`src/json_gen.cpp`](../../../../src/json_gen.cpp)）**：
   - 消费 `ModuleLoader` + `SemanticAnalyzer` 语义模型，为具名结构体生成幂等 `.hua` 模块：`Type_to_json`、`Type_write_json`（直出 `Buffer` 零中间 `Json` 树）与 `Type_from_json`（附精确 JSON Pointer 错误路径如 `/items/1/price`）。

## 2. 双端实测与“中间树 vs Buffer 直出”实测对照

| 验证项 | Windows 11 x64 | Ubuntu Linux x86_64 |
|---|---|---|
| `tests/stage1_io_json_tests.py`（含 `HUAB 40` 门禁 + 降级 `E6002` 拒绝） | **PASS** | **PASS**（已安装零 Wasmtime 便携 SDK `116` 文件） |
| `hua gen json` 2000 轮嵌套 `Order` 编码实测 | 中间树 `35.227 ms` vs Buffer 直出 **`24.871 ms`（1.42×）** | 中间树 `36.728 ms` vs Buffer 直出 **`22.584 ms`（1.63×）** |
| CTest 回归套件 | **6/6 PASS**（`9.53 s`） | **12/12 PASS**（`6.04 s`，覆盖 1.1～2.3 + 阶段 1 + 核心运行时） |
| `sync_stdlib_contract.py --check --skip-sdk --self-test` | **PASS (4/4)** | **PASS (4/4)** |
