# 2026-12-01 进程内轻量 x86_64 发射器、宿主容器稳定 ABI 与 `.huac` 持久化编译缓存方案

> 状态：**设计已归档，尚未实施**（基于 `main@4a6577f`）。

## 1. 背景与根因结论

截至 `main@4a6577f`，普通 `hua run`（源码 `.hua` 与 `.huab` 共享寄存器 VM）已在两条热循环上达到或接近 C++ `-O2`：
- 整数热循环稳态：`4.95 / 5.01 ms`（`1.09×` / `1.10×` C++ `-O2`）；
- `Point` 4 字段 `PlainRecord` + `range` + 直接调用内联：取模版 `8.13 / 8.24 ms`（`1.000×` / `1.014×` C++ `-O2`，相对关闭热循环提速 `59.1×`），纯位掩码版 `1.52 / 1.53 ms`（`298.9×` 提速）。

但 `List`（`~15 ms` vs `2.05 ms`）、`Map`（`~49 ms` vs `10.95 ms`）、`String`（`~82 ms` vs `8.86 ms`）、冷启动（`26.3 / 18.9 ms` vs `10.5 ms`）与 16 模块大程序自举（`C3` `~93–100 s` vs 原生 `C2` `~9.0–9.4 s`）仍未根治，核心原因有三：
1. **Wasmtime 沙箱内存墙**：Wasm 线性内存与宿主 C++ 堆隔离，无法直接解引用宿主 `ListData` / `MapData` / `StringValue` 指针；且每次热循环编译需走 `WAT → wat2wasm → Cranelift`（`3–8 ms`）并做软件溢出检查（5 条算术指令模拟 `OF`）。
2. **STL 布局非稳定**：`std::vector`、`std::string`、`std::shared_ptr` 布局随 C++ 标准库变化，机器码无法按固定偏移读写。
3. **缺方法级编译与持久化缓存**：冷启动每次重走前端解析/检查或全量 HUAB 校验，且非单循环热点（如自举编译器）仍完全跑在解释器中。

---

## 2. 前置任务（Step 0）：打通容器与字符串宿主内存边界

**结论：极有必要，且是一次投入、双向复用（进程内 JIT 与未来脱离 C++ 阶段 2 全模块机器码后端共享同一 ABI）。**

### 2.1 冻结稳定 C ABI 头布局（`static_assert(offsetof(...))` 锁死）
1. **`List<int>` 稳定视图（`HuaListI64Header`）**：
   ```cpp
   struct HuaListI64Header {
       std::int64_t* data;      // +0: 连续 int64 数组指针
       std::uint64_t len;       // +8: 当前元素个数
       std::uint64_t cap;       // +16: 已分配容量
       std::uint64_t revision;  // +24: 修改版本号
       std::uint8_t  int_fast;  // +32: == 1 表示纯 int64 连续存储
       std::uint8_t  writable;  // +33: 句柄级可写标志（入口结合 ListValue.writable 校验）
   };
   ```
   - 配套 `extern "C"` 慢路径：`hua_rt_list_i64_grow(ListData*, uint64_t min_cap)`（仅 `len == cap` 时调用，执行扩容与 `1,000,000` 上限检查）。
2. **`Str` 24B SSO 稳定布局（`HuaStr`）**：
   - 宿主 VM `StringValue` 与原生运行库 `hn::Str` 统一为同一 24 字节 SSO 布局（≤ 22B 短串内联，长串 `{ptr, len, cap_or_rc}`），机器码 3 条指令即可拿到 `(ptr, len)`。
   - 配套 `extern "C"` 慢路径：`hua_rt_str_concat`、`hua_rt_str_format_int`、`hua_rt_str_split`。
3. **`Map<K, V>` 开放寻址索引头（`HuaMapHeader`）**：
   - 保留现有 `entries` 顺序迭代语义的同时，为 `map[string]int` / `map[int]int` 维护紧凑开放寻址索引 `{buckets_ptr, mask, len, revision}` 供机器码直接探测；写冲突与 rehash 走 `extern "C" hua_rt_map_put_slow`。
4. **安全与语义不变式**：保持 Task 跨线程隔离、只读视图 `E4007`、`revision` 迭代失效检查与 GC 边追踪零退化。

---

## 3. 方案一（Step 1–2）：进程内轻量 x86_64 发射器（替换 Wasmtime）

直接替换 `src/register_native.hpp` 末端的 `WAT → wat2wasm → Wasmtime`，**完全复用现有 `NativeLoopLowerer`、`ranges()`、`trip_bound()` 与 `PlainInput` 基础设施**。

### 3.1 六个核心组件
1. **W^X 可执行内存池（`CodeArena`）**：
   - Windows：`VirtualAlloc(64KB, PAGE_READWRITE)` → 写入机器码 → `VirtualProtect(PAGE_EXECUTE_READ)` + `FlushInstructionCache`；随 VM 或进程级缓存生命周期释放。
2. **极简 x86_64 编码器（`X64Emitter`，~600 行零依赖 C++）**：
   - 仅编码 Hua 热点所需的 ~35 条指令：`mov`/`lea`/`add`/`sub`/`imul`/`cqo+idiv`/`div`/`and`/`or`/`xor`/`shl`/`sar`/`neg`/`cmp`/`test`/`setcc`/`cmovcc`/`jcc`/`jo`/`jmp`/`call reg`/`ret`，支持前向 label 与 `patch_rel32()`。
   - **硬件 `jo` 溢出检查**：直接复用 CPU `OF` 标志位，消除 Wasm 5 条软件溢出检查指令；编译单循环耗时由 `3–8 ms` 降至 **`< 0.08 ms`**。
3. **Win64 ABI 与寄存器分配**：
   - 统一入口签名 `int (*NativeEntry)(NativeVmCtx* ctx)`，仅传 1 个指针（`rcx`），彻底消除 `wasmtime_val_t[]` 封包开销；
   - `r15` 固定持 `NativeVmCtx*`，`r14` 持 `$steps`（仅非 uniform 循环需要），其余 11 个 GPR 按静态频次贪心分配，冷虚拟寄存器落栈帧 `[rsp + 32 + slot*8]`；严格维持 16B 栈对齐与 32B Win64 shadow space。
4. **`List<int>` / `Map` / `Str` 零装箱快路径与无副作用安全守卫**：
   - `List<int>`：入口验证 `int_storage && writable && 0 <= start && limit <= len`；**仅在入口已证明本次循环不会中途因预算/越界/溢出失败（或 `append` 已预留且不超过上限）时才进入写快路径**，杜绝“写了一半 deopt”的重复副作用；循环退出前统一按迭代次数递增 `revision`。
   - `Map` / `Str`：直接基于 `HuaMapHeader` / `HuaStr` 固定偏移做内联哈希探测与短串操作，慢路径调 `extern "C"` 帮手。
5. **Deopt 与精确诊断**：
   - 任意 `jo`/除零/越界/预算超限跳至 `.deopt` 恢复寄存器并返回 `0`，由 `register_vm.cpp` 在原 `header` 切回解释器精准复现原 `E4002`/`E4004`/`E4009`/`E4099` 与 `SourceSpan`。
6. **解除 Wasmtime 耦合**：为后续把 Wasmtime 完全外置为可选包（`HUA-D013`）扫清障碍。

---

## 4. 方案二（Step 3）：方法级 / 全模块静态类型机器码编译 + `.huac` 持久化缓存

解决冷启动与 16 模块大程序（含自举 `C3`）非单循环热点，并与“脱离 C++ 阶段 2”合一。

### 4.1 编译管道与统一调用约定
- **统一输入**：`hua run <file.hua>`（经前端得到 `C05 Core`）与 `hua run <file.huab>`（经 `read_huab` 恢复带类型元数据）共用同一低级类型化寄存器 IR（LIR）与 `X64Emitter`。
- **Hua Native Calling Convention**：`r15 = VmCtx*` 隐式首参；标量与未逃逸 POD 结构体直走寄存器，容器/字符串走 Step 0 稳定 ABI 指针，跨函数零 `Value` 装箱。

### 4.2 `pclntab` 冷路径诊断与可配计步
- 热路径不构造 `SourceSpan`/字符串，出错仅调 `hua_rt_trap(ctx, code_id)`；
- 冷路径通过只读 `PC → (file_id, line, col, fn_name_id)` 表（类比 Go `pclntab`）沿原生栈帧返回地址二分查找，还原 100% 精确 `called from` 栈；
- `default`/`compiler` profile 在函数入口与回边插 `sub [r15+budget], k; jbe slow_budget`（静态可证循环提至循环外）；`--release` 直接省去计步并可写出独立 PE/ELF。

### 4.3 `.huac` 持久化编译缓存格式与冷启动路径
- **缓存键**：`SHA256(emitter_abi_version + cpu_isa_flags + execution_profile + closure_file_digests)`，配合 NTFS 文件标识/mtime/size 快速校验（`< 1 ms`）。
- **镜像结构**（零外部链接器、加载即跑）：
  ```text
  [Header 64B]  magic="HUAC" | version | key_hash | entry_offset | text_size | rodata_size | reloc_count | pcln_size
  [.text]       位置无关/可重定位 x86_64 机器码（4KB 对齐）
  [.rodata]     24B HuaStr 常量、浮点/大整数常量、结构体布局元数据
  [.reloc]      {text_offset, runtime_symbol_id}（整数索引重定位表，加载时 O(N) 填宿主 extern "C" 地址）
  [.pclntab]    紧凑 PC → SourceSpan 映射表（仅异常时读取）
  ```
- **命中路径**：校验键（`~1 ms`）→ 载入 `.text`（`~0.5 ms`）→ 填 `.reloc` 表（`~0.1 ms`）→ `VirtualProtect(RX)` → 直接调用 `main`，目标端到端冷启动压至 **`~3–5 ms`**，16 模块 `C3` 逼近原生 `C2`（`~9–10 s`）。

### 4.4 与脱离 C++ 阶段 2 合一
- 先在 C++ 宿主落地 `X64Emitter` + `.huac` 并以全量差分/CTest/自举打磨稳定；
- 再将 ~1,000 行纯字节编码逻辑平移至 `selfhost/x64_emit.hua`，使自举编译器直接产出 `.huac` 与独立 PE `.exe`，摘除 `huaBin/` 中的 Clang/lld 与 `native_cpp.hua`。

---

## 5. 推荐实施顺序与验收门槛

| 阶段 | 范围 | 核心验收指标 |
| --- | --- | --- |
| **Step 0** | 冻结 `HuaListI64Header`、`HuaStr`（24B SSO）与 `extern "C"` 慢路径 | `static_assert` 偏移锁死；既有 CTest 与 46 组寄存器 VM 差分零回归 |
| **Step 1** | 进程内 `X64Emitter` + `CodeArena` 替换 Wasmtime，接入 `List<int>` 热循环 | 整数/Point/`List` 三项普通 `run` 稳态 `≤ 1.20×` C++ `-O2`；单循环编译 `< 0.1 ms`；精确计步与 `E4002`/`E4007`/`E4009`/`E4099` 一致 |
| **Step 2** | 接入 `HuaMapHeader` 与 `HuaStr` 快路径 | `Map`、`String` 普通 `run` 稳态 `≤ 1.20×` C++ `-O2`；全 5 项基准稳态收官 |
| **Step 3** | 方法级/全模块 LIR + `.pclntab` + `.huac` 持久化缓存接入 `hua run` | 缓存命中冷启动 `< 5 ms`；16 模块自举 `C3` 墙钟逼近原生 `C2` 且 `C2 == C3` 逐字节与步数一致 |
