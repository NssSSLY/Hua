# 2026-12-08 模块组 4：外部库生态对接（Native ABI v2.1、`packages/python` v2 与 `hua pkg bind`）

## 1. 背景、用户决策与跨机隔离约束

- **日期**：2026-12-08
- **基线提交**：`main@1d35244`
- **跨机并行约束**：另一台电脑（`iede` 电脑）已完成但尚未推送 2.3（DNS/IP/CIDR）与第 3 批（3.1–3.4）。本机实施第 4 模块组时严格保持：
  - **不递增 `HUAB` 归档版本号**（仍沿用 `HUA_NATIVE 2` 与既有 `HUAB format 30`，通过 `hua_api_v2::struct_size` 向后兼容扩展）；
  - **不触碰 `selfhost/stdlib_manifest.json`、`src/stdlib.cpp`、`src/parser.cpp`、`src/sema.cpp`**；
  - 仅更新直接涉及的运行时/CLI/设计决策段落，确保双机合并零冲突。
- **用户命名与能力决策**：
  - 放弃生涩编译器术语 `hua ffi` 与手工编写冗长 `hua.ffi.json` 签名清单；
  - 统一整合至现有 `hua pkg` 包管理命令族，命名为 **`hua pkg bind`**（`hua pkg bind python <module>` / `hua pkg bind cpp <header>` / `hua pkg bind --refresh`），自动解析 Python 包或 C/C++ 头文件中的常量、枚举、自由函数、类、构造函数、重载、方法与属性并生成类型安全的 Hua 包。

## 2. 实施切片与改动明细

### Slice 1：Native ABI v2.1 原位二进制兼容扩展
- 文件：[include/hua/native.h](../../../../include/hua/native.h)、[src/external.cpp](../../../../src/external.cpp)、[src/native_external.cpp](../../../../src/native_external.cpp)
- 改动：
  - 新增 `HUA_SLICE = 8`、`HUA_MAP = 9` 与能力检测宏 `HUA_API_HAS_V2_1(api)`（校验 `api->struct_size >= offsetof(hua_api_v2, map_put_str) + sizeof(api->map_put_str)`）；
  - 在 `hua_api_v2` 尾部追加 11 个宿主回调：`bytes_uninit`（单次预分配零二次拷贝构造 `Bytes`）、`slice_len`、`slice_get`、`slice_new`、`slice_ints_new`、`slice_floats_new`、`map_len`、`map_keys_str`、`map_get_str`、`map_new_str`、`map_put_str`；
  - `.huam`（`HUA_NATIVE 2`）签名校验器同步放行同构切片 `[]T`（`T ∈ {bool, int, float, string, Bytes, NativeHandle}`）与字符串键字典 `map[string]T`（同时兼容 `selfhost/` 内部规范形式 `map<string,T>`）；
  - 已编译的旧 `HUA_NATIVE 2` 动态库（如 `packages/sqlite`）无需重编即可原样加载运行。

### Slice 2：`packages/python` v2 动态运行时桥接器
- 文件：[packages/python/hua.package.json](../../../../packages/python/hua.package.json)、[packages/python/python_native.huam](../../../../packages/python/python_native.huam)、[packages/python/python_native.cpp](../../../../packages/python/python_native.cpp)、[packages/python/package.hua](../../../../packages/python/package.hua)
- 改动：
  - **零编译期 `<Python.h>` / `.lib` 依赖**：运行时通过 `LoadLibraryExW` / `dlopen` 动态加载系统或虚拟环境的 `python3XX.dll` / `libpython3.XX.so`，按顺序自动探测显式路径、`HUA_PYTHON_DLL`、`VIRTUAL_ENV`、`CONDA_PREFIX`、向上查找 `.venv`/`venv` 的 `pyvenv.cfg`（自动挂载 `site-packages`）以及系统 Python 3.9–3.14；
  - **信号隔离**：使用 `Py_InitializeEx(0)` 初始化 CPython，避免抢占 Hua `std.signal` 的控制台信号处理器，主初始化后调用 `PyEval_SaveThread()` 释放 GIL，每次跨边界调用通过 `PyGILState_Ensure` / `PyGILState_Release` 严格配对；
  - **全能力桥接**：代次化 `py.Object`（析构器自动持 GIL `Py_DecRef`）、零 JSON 标量/切片/字典转换、`**kwargs` 关键字参数调用（`call_kw` / `call_method_kw`）、`PyBytes_FromObject` + `bytes_uninit` Buffer Protocol 缓冲区传递（支持 `bytes` / `bytearray` / `memoryview`），以及结构化异常提取（`domain = "python"`、`code = <PythonExceptionClass>`，携带格式化 traceback）；同时保留 v0.1 自由函数别名（`getattr`/`setattr`/`to_json`/`shutdown`）确保向后兼容。

### Slice 3：`hua pkg bind` 自动解析与包生成器（Python + C/C++）
- 文件：[include/hua/pkg_bind.hpp](../../../../include/hua/pkg_bind.hpp)、[src/pkg_bind.cpp](../../../../src/pkg_bind.cpp)、[src/main.cpp](../../../../src/main.cpp)、[src/pkg_lock.cpp](../../../../src/pkg_lock.cpp)、[CMakeLists.txt](../../../../CMakeLists.txt)
- 改动：
  - `hua pkg bind python <module> [-o <dir>] [--name <pkg>] [--venv <dir>] [--python <exe>] [--sys-path <dir>]`：使用目标 Python 的 `inspect` 与类型注解反射模块常量、自由函数、类、构造函数、实例方法与 `@property`（含返回类型注解映射），自动生成带类型签名的 `package.hua`（含可选参数函数的 `*_kw` 关键字参数重载）、`hua.package.json` 与 `hua.bind.json`，并在外部工程 `packages/python` 自动共享运行时桥接包；
  - `hua pkg bind cpp <header.h/.hpp> [-o <dir>] [--name <pkg>] [--lib <lib>] [-I <inc>] [--source <src.cpp>] [--namespace <ns>]`：调用随包 `clang++ -x c++ -std=c++20 -Xclang -skip-function-bodies -Xclang -ast-dump=json`，通过 O(1) 内存流式顶层 AST 过滤器剔除 `namespace std` 与系统头巨型节点（将 ~200 MB STL AST JSON 实时压缩至 KB 级用户声明），自动解析 `namespace`、`enum`/`enum class`、自由函数、C++ `class`（构造函数、多态重载自动编号、成员方法、`static` 方法、代次化 `NativeHandle` 析构器）、`std::string`/`std::vector<int64_t|double|std::string|uint8_t>` 类型映射与 `try { ... } catch (const std::exception&)` → `std.error.Value` 异常保护，生成 `<pkg>_bridge.cpp`、`<pkg>_native.huam`、`package.hua` 并直接编译产出 `<pkg>_native.dll`/`.so`；
  - `hua pkg bind --refresh [<dir>]`：读取包内 `hua.bind.json` 一键重扫上游 Python 模块或 C++ 头文件并重编；
  - `src/pkg_lock.cpp` 同步识别 `hua.package.v1` 的 `"deps"` 与 `"dependencies"` 字段，使 `hua pkg lock` / `hua pkg check` 完整锁定所有绑定包及共享运行时依赖。

## 3. 正确性与回归验证（Windows x64 本机实测）

1. **端到端专项测试 `tests/step4_pkg_bind_tests.py`（已注册为 `step4_pkg_bind` CTest）**：
   - `hua pkg bind python math`：成功解析标准库 `math`（56 个函数、3 个常量，`pm.pi` 与 `pm.sqrt` 调用验证通过）；
   - `hua pkg bind python analytics_pkg --name analytics`：成功解析自定义模块（常量、`scale_scores` 默认参数与 `scale_scores_kw` 关键字参数、`memoryview` 零二次拷贝 `Bytes`、`Pipeline` 类构造/方法/带类型 `@property count() -> int`、`ValueError` 结构化映射至 `domain="python", code="ValueError"`）；
   - `hua pkg bind cpp cipher_box.hpp --source cipher_box.cpp`：成功解析含 `<vector>`/`<string>`/`<stdexcept>` 的 `namespace crypto_ext`（`enum class Mode`、`std::vector` 切片与 `Bytes` 互传、`class Vault` 双重载构造函数、`static` 与 `const` 方法、C++ `std::invalid_argument` 异常转为 `Result.Err`、关闭后二次访问拦截 `ClosedOrInvalidHandle`）；
   - `hua pkg bind --refresh`（Python + C++）、`hua pkg lock`、`hua pkg check`、`hua check`、`hua interpret`、`hua run` 及无源码便携 `bundle/app.huab` 全部通过（`ALL MODULE GROUP 4 EXTERNAL ECOSYSTEM CHECKS PASSED`）。
2. **既有扩展、锁文件与运行时回归**：
   - `ctest --test-dir tests/build -R "archives_extensions|step4_pkg_bind|stdlib_contract|semantics_runtime|task_runtime|signal_step2_1"`：**6/6 全部通过**；
   - `python tests/p3_pkg_lock_tests.py tests/build/hua.exe`：**通过**；
   - `python tests/step2_2_ergonomics_tests.py tests/build/hua.exe` 与 `python tests/step2_2_concurrency_tests.py tests/build/hua.exe`：**通过**。
3. **平台边界说明**：Windows x64 已在本地完整编译并端到端实测通过；Linux x86_64 代码路径（`dlopen` `libpython3.XX.so` 与 `-fPIC` `.so` 编译）已同步实现，待 Linux 机器实机复验。

## 4. 第 1 批性能优化与易用性增强（同日跟进）

- **改动**：
  1. `hua_api_v2` 追加 `slice_copy_ints` / `slice_copy_floats`（`HUA_API_HAS_BULK_SLICE`），消除逐元素 `slice_get` 装箱与 `NativeCall::get` `O(N^2)` 线性扫描（`NativeCall::get` 同步升级为尾项快路径 + `>16` 元素哈希索引 O(1) 查找）；
  2. `packages/python` 增加进程级模块与可调用对象缓存（`call_module_fn` / `call_module_fn_kw`）及 `sys.path` 注入去重，生成的 Python 包装改用直接切片字面量并即时释放临时参数/返回值句柄；
  3. `hua pkg bind` 新增 `--add [--project <dir>]` 自动创建或原子更新项目 `hua.package.json` 的 `"deps"`（Python 绑定同步登记 `"python"` 运行库）。
- **同机同输入 A/B 实测对比（Windows x64 `hua.exe run --execution-profile compiler`）**：
  - C++ `[]int` 切片输入（10,000 元素 × 200 次 = 200 万元素）：`7,396.79 ms` → **`3.05 ms`**（`3,698.4 ns/elem` → **`1.525 ns/elem`**，**提速 `2,424.7×`**）；
  - C++ 标量调用（100,000 次 `fast_add`）：`269.70 ms` → **`162.30 ms`**（`2.70 µs/call` → **`1.62 µs/call`**，**提速 `1.66×`**）；
  - Python 绑定函数调用（5,000 次 `pm.sqrt`）：`103.69 ms` → **`67.96 ms`**（`20.74 µs/call` → **`13.59 µs/call`**，**提速 `1.53×`**，追平手动缓存句柄 `12.17 µs/call` 且零临时句柄残留）；
  - C++ `Bytes` 1 MiB × 200 次往返：保持 **`1,214 MB/s` 单向（`2.43 GB/s` 双向）**；
  - 真实三方 Python 包探测：`math`、`zlib`、`yaml`（32 类 26 函数）、`numpy`（32 类 128 函数 4 常量）一键 `hua pkg bind python` 全部零修改通过 `hua check`。

## 5. 第 2 批：`HUA-D047` 第二片 `@repr(C)` 结构体互传（同日跟进）

- **身份/输入**：用户确认语法偏好 `@repr(C)`，指示不等 `iede` 电脑合流直接在 `master` 开启第 2 批，完成后再合流校验；约束保持不递增 HUAB（沿用 format 30 + 结构元数据 `repr_c` 标记）。
- **改动**：
  - 新增 [include/hua/c_layout.hpp](../../../../include/hua/c_layout.hpp)、[src/c_layout.cpp](../../../../src/c_layout.cpp)：按声明顺序（`RecordLayout::declared_fields`，因 `names` 按字母排序）计算 C ABI 偏移/对齐/尾填充与 64 位 FNV-1a 布局哈希，实现 `cstruct_pack`/`cstruct_bytes`/`cstruct_unpack`；`CStruct` 以保留名结构承载，不新增 `Value` 变体。
  - 宿主前端/运行时：`parser.cpp`（`@repr(C)` 仅 struct，其余 E2002）、`sema.cpp`（字段白名单、非空、无环 E3004；`sizeof`/`alignof`；三个内建类型规则）、`array.cpp`、`record_fields.cpp`、`runtime.cpp`（`cstruct_unpack` 二元参数）、`archive.cpp`、`module.cpp`（`CStruct` 进入保留名与链接原语表，修复 `$10$CStruct` 前缀误链接）、`lsp.cpp`。
  - Native ABI：`HUA_CSTRUCT = 10`、`cstruct_read`/`cstruct_new`、`HUA_API_HAS_CSTRUCT`。
  - `selfhost/`：parser/modules/types/lowering/bytecode/bytecode_verify/archive 同步；`stdlib_manifest.json` 核心内建追加 3 项并经 `sync_stdlib_contract.py --write` 重新生成 `catalog.hua` 等。
  - `hua pkg bind cpp`：无基类、无用户声明成员函数、字段公开非位域且均在白名单的记录自动生成 `@repr(C) pub struct` + `_zero_<T>()`，桥接 C++ 生成 `static_assert(sizeof/alignof)` 与 `cstruct_read`/`cstruct_new`（按值、`const T&`、`T&&`、输入 `const T*`）。
- **过程中失败与修复**：① `c_layout.cpp` 误含不存在的 `hua/diagnostic.hpp`；② 链接器未把 `CStruct` 视为原语（`unknown type '$10$CStruct'`）；③ 运行时 `cstruct_unpack` 仍按一元参数校验（`E4003 builtin argument count mismatch`）；④ 负例夹具含分号（E1001）改为换行；⑤ 自举 `catalog.core` 缺 `cstruct_*`（E3001）→ 补清单重新生成；⑥ 测试中 `hua run selfhost/archive_main.hua` 超 90 秒（宿主构建自举编译器约 214–224 秒，`HUA-D036`）→ 改为先 `hua build` 编译器 HUAB（600 秒上限，可用 `HUA_SELFHOST_COMPILER_HUAB` 复用）。
- **验证（Windows x64）**：`python tests/step4_pkg_bind_tests.py` 全过，含 C++ `Vec2`（8B/4）与带填充嵌套 `PacketHeader`（32B/8）POD 绑定与 `static_assert`、`interpret`/`run`/无源码 HUAB、6 项 `@repr(C)` 编译期负例，以及自举编译器产出 HUAB 执行输出 `16 8 9 123456789`。CTest 回归结果见下行。
- **CTest（2026-12-09 记录）**：`semantics_runtime`、`record_layout`、`archives_extensions`、`vm_modules`、`lsp_protocol`、`frontend`、`cli_contract`、`binary_collections`、`struct_cow` 通过；`stdlib_contract` 仅报 SDK 漂移（`huaBin/src/compiler/` 的 `stdlib_manifest.json`/`catalog.hua`/`archive.hua`/`types.hua`/`modules.hua` 与 `selfhost/` 不同），属于 `selfhost/` 修改后未重装配 `huaBin` 的预期结果，`sync_stdlib_contract.py --repo .` 检查模式本身通过。`hua_operand_stack_tests` 目标因缺少 `experimental/s2-1/operand_stack.hpp` 无法编译，为既有问题，与本批无关。
- **未验证**：Linux x86_64；`--release` 原生后端对 `cstruct_*` 未接入（`native_mode = pending`）。
