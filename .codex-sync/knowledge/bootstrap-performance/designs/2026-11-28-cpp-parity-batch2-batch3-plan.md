# 对标 C++ `-O2` 性能攻坚：第二批与第三批任务级实施方案（2026-11-28）

> **文档生命周期约定（按用户 2026-11-28 指令）**：
> 本文件与 `docs/VM与自举性能改造分析.md` 第 0.3 节登记的**第二批、第三批待办任务级方案**仅在待实施期间保留；**每完成一批验收后，立即从活文档（`docs/VM与自举性能改造分析.md` 与 `docs/设计决策与未决事项.md`）中移除对应的待办方案描述**，仅保留最终实测结论与验收链接。

---

## 第二批任务级方案：原生字符串 SSO 与开放寻址 `Map` 异构直连（目标：反超 C++ `std::unordered_map`）

### 1. 目标基线（AMD Ryzen 7 9700X, Clang 23.1.2 `-O2 -static`）
- `05_map_ops`（2 万键插入 + 20 万次字符串键查询，预热内核）：当前 `42.54 ms` → **目标 `<= 7.0 ms`**（反超 C++ `std::unordered_map` `11.05 ms`）。
- `06_string_ops`（10 万次字符串拼接 + `split(",")` + 长度统计，端到端）：当前 `63.85 ms` → **目标 `<= 19.5 ms`**（追平 C++ `19.55 ms`）。
- 同时降低自举编译器 `selfhost/` 自身的符号表、类型名拼接与模块导出查找分配量。

### 2. 子任务拆解与实施边界

1. **任务 2.1：`hn::Str` 24 字节内联 SSO（Small String Optimization）**
   - **位置**：`include/hua/native_rt.hpp`（`class Str`、`struct StrRep`）与 `selfhost/native_cpp.hua`（字符串字面量发射）。
   - **设计**：
     - 将 `hn::Str` 从单指针 `8B` 升级为固定 `24B` 联合布局（小端架构下末字节 `tag_len` 区分：`<= 22` 字节原位存储 UTF-8 字节与 `\0`，**0 堆/池分配、0 引用计数开销、平凡拷贝**；`> 22` 字节或编译期长字面量走 `StrRep*` 引用计数池 + 缓存 64 位 FNV-1a 哈希）。
     - 编译期 `<= 22` 字节的字符串字面量直接生成 `constexpr`/静态内联 `Str`，彻底消除短字面量的 `StrRep` 间接寻址。
2. **任务 2.2：高频 `std.strings` 纯函数去桥接（`typed_builtin` 直连）**
   - **位置**：`selfhost/stdlib_manifest.json`、`tests/tools/sync_stdlib_contract.py`、`selfhost/native_cpp.hua`、`include/hua/native_rt.hpp`。
   - **范围**：将 `format_int`（栈上 `char[68]` + `std::to_chars`，直接构造 SSO `Str`）、`len_bytes`、`is_empty`、`contains`、`index`、`last_index`、`trim`、`trim_prefix`、`trim_suffix` 迁入 `typed_builtin`，消除 `call_builtin` 的 `hua::Value` 装箱往返；保留全部进制范围校验（`base in 2..36`，非法报 `E4005`）与 UTF-8 不变量。
3. **任务 2.3：`Map<Str, V>` 透明异构查询与短串拼接窥孔融合**
   - **位置**：`include/hua/native_rt.hpp`（`MapRep`、`at`、`has`、`erase`、`map_get_or`）与 `selfhost/native_cpp.hua`。
   - **设计**：
     - 利用 `MapRep<Str, V>` 已有的紧凑开放寻址结构与 `find_text(std::string_view)`，在 `native_cpp.hua` 对 `m[k]` / `has(m, k)` / `maps.get_or(m, k, d)` 识别 `k` 为 `Str + format_int(...)` 或 `Str + Str` 临时拼接时，直接在栈缓冲（`<= 128B`）拼出 `std::string_view` 调用 `find_text`，使查询路径达成 **0 次内存分配**。
   - **优化 `hn::split`**：对短分隔符采用单遍扫描或预估容量 `Slice<Str>`（配合 24B SSO `Str`，子串 `<= 22B` 时切片元素完全内联在 `std::vector<Str>` 连续内存中，无二次堆分配）。

### 3. 验收门禁
- 四路径（`hua run`、宿主 HUAB、自举 HUAB、`hua build --release`）与负例错误码一致；
- `stdlib_contract` CTest 含 4 项篡改负例通过；
- 重建 `huaBin/` 达成 16 模块 `G1 == G2` 与 `C2 == C3` 逐字节不动点；
- 同机复跑 `run_cross_bench.py`，验证 `05_map_ops` 与 `06_string_ops` 达标；验收后移除活文档中的第二批待办描述。

---

## 第三批任务级方案：VM 零装箱数据面与静态类型 Copy-and-Patch 基线 JIT（目标：VM 入口逼近 C++）

### 1. 目标基线
- **阶段 3A（零装箱 VM 数据面）**：`04_list_vec` VM HUAB 从 `244 ms / 59 MiB` 压至 `<= 25 ms / <= 12 MiB`；`07_struct_compute` VM HUAB 从 `399 ms / 24.6 MiB` 压至 `<= 30 ms / <= 10 MiB`；16 模块 `C3` VM 自举耗时与内存同步显著下降。
- **阶段 3B（Copy-and-Patch 基线 JIT，可选跨平台/Windows x64 首批）**：`hua run`（源码与 HUAB）在预热计算内核上逼近 C++ `-O2`（`1.0×–1.3×`），且保持亚毫秒级 JIT 编译延迟与完整预算/异常栈追踪语义。

### 2. 子任务拆解与实施边界

1. **任务 3.1：同构无装箱 `hua::ListData` 与开放寻址 `hua::MapData`（阶段 3A-1）**
   - **位置**：`include/hua/value.hpp`、`src/value.cpp`、`src/binary_stdlib.cpp`、`src/collections_stdlib.cpp`、`src/gc.cpp`。
   - **设计**：
     - `ListData` 按 `element_type` 采用 `std::variant<std::vector<int64_t>, std::vector<double>, std::vector<Value>>`：标量列表直接存紧凑 `int64_t`/`double`（GC 扫描 `O(1)` 直接跳过无边标量数组！），仅在与通用 `Value` 交互边界按需读写标量。
     - `MapData` 将红黑树 `std::map<MapKey, Value>` 替换为保序/惰性排序的开放寻址表（与 `native_rt.hpp::MapRep` 同构，迭代时 `ensure_sorted()` 保持升序键遍历合同）。
2. **任务 3.2：纯标量结构体 `PlainRecord` 原位构造与静态字段槽位 + `unwrap` 字节码融合（阶段 3A-2）**
   - **位置**：`include/hua/bytecode.hpp`、`src/bytecode.cpp`、`src/vm.cpp`、`selfhost/{bytecode,bytecode_verify,archive}.hua`（若涉及新操作码则同步升级 HUAB 版本；若在加载期 `CodeLayout` 内部重写为虚拟融合指令则**无需更改磁盘 HUAB 格式**！）。
   - **设计**：
     - **优先采用加载期 `CodeLayout` 超指令重写（Zero-HUAB-Format-Change Superinstructions）**：在 `VirtualMachine::code_layout()` 构建期扫描字节码，将 `Call($std$list$get/append/set) + Call(unwrap)` 融合为内部快径分派，跳过 `Cow<ResultValue>` 的 `shared_ptr` 分配；
     - 对字段全为标量且 `<= 8` 槽的结构体，`Op::Struct` 直接在栈槽构造 `PlainRecord`（0 次 `StructData` 堆分配），`Op::Member` 缓存 `(RecordLayout*, slot_index)` 单指令读取 `cells[idx]`。
3. **任务 3.3：16B 紧凑 `Value` 与 `[[clang::musttail]]` 寄存器化分派（阶段 3A-3）**
   - **设计**：将 `StructValue`/`Callable`/`PlainRecord` 收敛为 8B 句柄 + 8B 类型标签头使 `sizeof(Value) == 16`，并在 Clang 构建下启用 `[[clang::musttail]]` 独立 handler 直接线索化分派。
4. **任务 3.4：基于静态类型字节码的 Copy-and-Patch 基线 JIT（阶段 3B）**
   - **设计**：针对热循环/高频函数（执行计数超阈值），利用 HUAB 已知静态类型将超指令流一对一贴片为预编译机器码 Stencil（保留步数预算递减与 `Diagnostic` 异常边界回退），在 Windows/Linux/macOS 上零外部依赖达成机器码级吞吐（iOS 因系统禁止 `WX` 页自动回退阶段 3A 的 `musttail` 解释器）。

### 3. 验收门禁
- 全部 C04/A07（`206/206`）、`stdlib_contract`、四路径回归及 `C2 == C3` 逐字节不动点 100% 通过；
- 同机 `ab_bench.py`、`run_cross_bench.py` 与完整 16 模块 `C3` 自举实测无退化且达到目标量级；每完成一阶段即从活文档移除对应待办方案段落。
