# 步骤 2.2 跨任务协作与并发演进详细设计（三层渐进方案）

- **日期**：2026-12-05
- **基线**：`main@cd2fada`（2.1 `std.signal` / `HUAB 38`）及 2.1 P1 修复
- **前置证据**：
  - [2.2 整批撤回记录](../../../checkpoints/2026-12-05-step2-2-withdrawal.md)
  - [旧通道性能归因与分配点剖析](../runs/2026-12-05-channel-costs.md)
  - [标准库设计与实现路线](../../../../docs/标准库设计与实现路线.md#concurrency-replan)
- **状态**：设计待审（候选方案，未实施、未开放公开接口）

---

## 1. 背景与核心问题定义

2026-12-05 撤回的第一版 `std.channel`（`HUAB 39`）暴露出两个结构性问题：

1. **热路径架构失配**：在 20,000 次整数收发下，Hua 原生 EXE 耗时 27–52 ms、VM 耗时 50–78 ms，对照裸 Go 仅 1.0–6.2 ms（慢 17–40 倍）。分配剖析显示，**86.1% 的堆申请字节**（40,000 次操作累计 210 MB、34 万次 `new`）来自每次 `send`/`recv` 即使队列立即可用也无条件创建两层 C++ 协程帧（`invoke_resumable` 3200B + `channel_operation` 1328B）、`Waiter`、`ResultValue` 并进出 `NativeFiber`。
2. **运行时地基欠账被掩盖**：现有 `TaskRuntime`（[src/tasks.cpp](../../../../src/tasks.cpp)）本身存在两项直接制约服务端/批处理稳定性的硬伤：
   - **失败传播延迟**：`end_group_async`（`L128`）与 `finish_async`（`L120`）按创建顺序串行 `co_await wait_task(..., children[i], ...)`；若 `children[0]` 阻塞 2 秒、`children[1]` 在 10 ms 失败，取消信号要等 `children[0]` 自然结束才发出。
   - **子任务记录只增不减**：`start_resumable`（`L38`）检查 `children.size() >= 4096` 触发 `E4099`，但 `end_group_async` 退出后并不收缩 `children`，根作用域长跑循环累计创建超过 4096 个短任务必然撞限。

因此，新 2.2 不再“先造通用通道再调优”，而是拆分为 **三个边界清晰、可独立交付验收的渐进切片（`2.2a` → `2.2b` → `2.2c`）**，并把与近期业务无关的语言级大改造（嵌套预算树、传递性不可变共享类型系统）剥离到长期设计待办，避免阻塞 2.3（DNS/IP）与 3.x（I/O、JSON、HTTP 路由、SQL）。

---

## 2. 总体架构与三层切片总览

```text
┌──────────────────────────────────────────────────────────────────────┐
│ 2.2c（按证据触发）· 运行时 TryFastSync 两段协议 + 轻量有界 Channel<T> │
│   - 先同步探测就绪路径，零协程帧/零 Waiter；真阻塞才挂起              │
│   - 仅当 B 用例或 3.3 连接池/推送流证明确需推送队列时再开放公开 API    │
├──────────────────────────────────────────────────────────────────────┤
│ 2.2b（纯 Hua SDK）· 批处理与流控帮手（零 C++ 复杂度，零 HUAB 升级）   │
│   - 覆盖有限输入保序批处理、有界并发窗口、按需拉取/分块流              │
│   - 只跨 Task 传分片区间或批次数据，绕开逐项装箱与协程帧开销           │
├──────────────────────────────────────────────────────────────────────┤
│ 2.2a（地基必修）· A/B/C 基线夹具 + Task 运行时两项确定修复            │
│   - 修复 taskgroup / root 作用域 fail-fast 失败传播                   │
│   - 回收已完成且已观察的子任务记录（解除 4096 累计创建上限）           │
│   - 不升 HUAB、不改语言语法、兼容 2.1 全部公开合同                    │
└──────────────────────────────────────────────────────────────────────┘
```

---

## 3. 切片 2.2a：A/B/C 基线夹具与 Task 运行时地基修复

### 3.1 第一批交付：三个可复跑应用基线（`tests/fixtures/`）

| 用例 | 业务模型与输入规模 | 对照组 | 核心观测指标 |
|---|---|---|---|
| **A · 有限批处理** | 有序文件清单（0 / 1 / 257 / 4097 项，含空文件、首项慢、中途读失败），按输入下标汇总长度与确定性校验值 | 串行参考 vs 固定 1/4 分区 worker vs 逐项 `spawn`（4097 项检验记录回收） | 总耗时、创建任务总数、最大并发在途数、保序暂存量、错误位置一致性 |
| **B · 持续输入与慢消费者** | 1 MiB / 16 MiB 固定 4 KiB 分块流（内存生成器 + 复用 `p2-http-concurrency.hua` 本机 TCP 夹具），控制暂停/恢复/提前退出/EOF | 按需拉取 vs 固定并发 worker 直接消费 | 窗口 `W` 内在途项数与字节高水位、暂停后上游背压是否生效、恢复后无丢/重/乱序、关闭后无泄漏连接 |
| **C · 失败传播与清理** | 根作用域与显式 `taskgroup`：先启动可取消等待任务（期限 0.5s / 2s），确认就绪后放行第二个任务触发已知位置运行时错误 | 无失败 / `Result.Err` / 显式取消 / `timeout` / 嵌套 `taskgroup` | 失败触发到取消发出的延迟（须与前序任务期限无关）、所有已开始清理恰好执行一次、主错误码与源码位置稳定性 |

### 3.2 修复 1：`taskgroup` 与根作用域 Fail-Fast 失败传播

- **涉及文件**：[src/tasks.cpp](../../../../src/tasks.cpp#L117-L130)、[include/hua/tasks.hpp](../../../../include/hua/tasks.hpp)
- **现状缺陷**：`end_group_async` 与 `finish_async` 按 `i = start .. children.size()-1` 顺序逐个 `co_await wait_task(...)`，前序慢任务会阻塞后续已失败任务的取消广播。
- **目标状态机**：
  1. 进入 `end_group_async(id, span)`（或 `finish_async(cancel)`）时，确定归属区间 `[start, end)`（`end = children.size()`）。
  2. 若 `context.unwinding` 或父级已请求取消，立即向 `[start, end)` 全部子任务置 `cancellation->requested = true` 并调用 `notify_task_scheduler()`。
  3. **并发等待与即时取消循环**：
     - 扫描 `[start, end)`：
       - 若存在任一未观察且已结束的 `child` 带有 `child->error != nullptr`，**立即**广播取消 `[start, end)` 中所有尚未结束的兄弟任务，并调用 `notify_task_scheduler()`（不等待 `children[start]` 先结束）。
       - 若仍有未结束的子任务，`co_await Suspend` 的就绪谓词设为：
         - “`[start, end)` 中任意先前未结束的子任务变为 `finished == true`”，或
         - “非 cleanup 状态下父级取消被触发”。
  4. **确定性收尾与错误选择**（严格保持 `E0-E03` / `E0-E04` 合同）：
     - 直到 `[start, end)` 全部 `finished == true` 才离开等待阶段（保证父作用域返回时不存在仍在运行或操作资源的子任务）。
     - 全部结束后，按创建顺序 `i = start .. end-1` 逐项执行：
       - 若 `!observed(children[i])`，补齐 `output` 归并、标记 `observed = true`、调用 `can_discard_result` / 校验结果并记录按创建顺序出现的首个 `error`（`first`）。
     - 若存在 `first`（且非强制丢弃的 `cancel` 收尾），在清理完成后重抛 `first`。
- **不变量**：
  - 取消延迟从 `O(前序最慢任务期限)` 降至 `O(故障发现 + 兄弟任务取消检查点响应)`。
  - 正常 `Result.Err` 仍是普通返回值，**不会**触发 fail-fast 取消。
  - 若某子任务已被用户显式 `await`（`observed == true`），不重复归并输出也不重复重抛其已处理错误。

### 3.3 修复 2：已完成子任务记录回收（解除 4096 累计创建上限）

- **涉及文件**：[src/tasks.cpp](../../../../src/tasks.cpp#L36-L50)、[src/tasks.cpp](../../../../src/tasks.cpp#L117-L130)
- **现状缺陷**：`children` 仅在 `finish_async` 清空；`end_group_async` 不裁剪尾部；长跑循环中即使任务已 `await` 结束，`children.size()` 仍持续增长直至触发 `E4099`。
- **回收规则（两层安全回收）**：
  1. **组退出尾部 O(1) 截断**：`groups` 是严格 LIFO 栈，`end_group_async` 在 `[start, end)` 全部收尾完成后，区间 `[start, end)` 必然位于 `children` 尾部，直接执行 `children.resize(start)`（若期间无嵌套变更，即刻归还全部槽位）。
  2. **活跃区间惰性压缩**：在 `start_resumable` 中，当 `children.size() >= 1024`（或撞 `4096` 阈值前），仅在当前最内层活跃组起点 `active_start = groups.empty() ? 0 : groups.back().second` 之后的子区间 `[active_start, children.size())` 内，执行 `std::erase_if` 移除满足 **`state->finished && state->observed`** 的条目。
- **安全性证明**：
  - **不影响外层 `groups` 索引**：所有被移除的条目下标均 `>= groups.back().second`，任何外层组记录的 `start` 索引保持完全不变。
  - **不影响用户持有的 `Task<T>` 句柄**：用户侧 `TaskValue` 持有独立的 `std::shared_ptr<TaskState>`；对已观察任务的重复 `await` / `task.done` / `task.state` 仍直接读该 `TaskState`，与 `children` 登记表解耦。
  - **不丢未观察错误与未归并输出**：未观察（`!observed`）或未完成（`!finished`）的任务绝不提前移除，保证作用域退出时必定被等待和检查。
  - **并发上限不变**：同时运行子任务硬上限（`running < 64`）与单作用域未收尾任务上限（4096）保持不变，防止失控派生耗尽内存。

### 3.4 2.2a 验收门槛
- C 用例：前序等待任务期限从 `0.5s` 增至 `2.0s` 时，故障传播到取消发出的延迟稳定保持在毫秒级（不随期限线性拉长）；清理恰好执行 1 次；无悬挂子任务。
- A 用例：4097 项逐项 `spawn + await` 与分区任务均可在单作用域内正常完成，不再误报 `E4099`；同时保留“单作用域同时未收尾 > 4096 项仍报 `E4099`”的反例测试。
- 现有 `task_runtime` / `task_resume_*` / `signal_step2_1` / `stdlib_contract` CTest 全部通过；不升 HUAB。

---

## 4. 切片 2.2b：纯 Hua 并发批处理与流控帮手（候选，待 2.2a 数据冻结）

### 4.1 设计原则
- **适用边界**：覆盖约 80% 服务端与 CLI 并发场景（批量文件/HTTP 处理、分块流式消费），无需引入跨任务逐项通信通道。
- **零 C++ 侵入**：全部以纯 Hua SDK 模块实现（如 `std/conc.hua`，归属 `std.conc`，待用户确认命名后登记 `selfhost/stdlib_manifest.json` 的 `source_modules`），**不升 HUAB**。
- **贴合 Hua 真实语言边界**：不依赖尚未实现的跨 Task 可变引用或 trait 约束；利用“分区下标区间 + 固定 worker 数量 + 父任务保序合并”规避逐项 `Value` 装箱与协程帧分配。

### 4.2 候选接口（待 A/B 用例复盘后冻结）

| 候选函数 | 签名草案 | 语义与用途 |
|---|---|---|
| `partition_ranges` | `(total int, workers int) Result<[][]int, string>` | 将 `[0, total)` 均匀切分为 `<= workers` 个 `[start, end)` 半开区间，供固定数量 `spawn` worker 分区处理并天然保序合并 |
| `chunk_slices` | `<T>(items []T, chunk_size int) Result<[][]T, string>` | 将输入切片按固定窗口切块，控制单批次内存与在途规模 |
| `bounded_window` | 迭代/拉取模式（待 B 用例实测后定型） | 消费者按窗口 `W` 主动拉取下一批数据，天然具备背压与提前退出关闭能力 |

### 4.3 2.2b 验收门槛
- A 用例（257 / 4097 项文件或内存计算）：Hua 原生发布对比同等保序 Go 实现，目标耗时比 **≤ 1.20**；分别报告 VM 与原生结果。
- B 用例（1 MiB / 16 MiB 慢消费者）：输入放大 16 倍后，应用层在途项数与字节高水位保持受窗口 `W` 约束，暂停消费后背压传导至上游，提前退出后所有任务与连接干净关闭。
- 通过 Windows 五路径（AST、源码 VM、宿主/自举无源码 HUAB 38、`--release` 原生 EXE）及 `stdlib_contract`。

---

## 5. 切片 2.2c：统一 `TryFastSync` 两段式协议与按需轻量 `Channel<T>`

> **启动门禁**：
> - **子项 2.2c-1（`TryFastSync` 运行时协议）** 可在 2.2a/2.2b 之后独立实施，直接优化 `std.signal.wait`、`std.tcp` 与未来所有可挂起内建函数，无公开 API 破坏。
> - **子项 2.2c-2（公开 `std.channel`）** 仅当 B 用例或 3.3（HTTP 连接池 / 长连接推送流）提供明确证据、证明“按需拉取 + Acceptor + 分区 worker”无法干净表达时才启动，届时再冻结 `HUAB 39`。

### 5.1 子项 2.2c-1：`TryFastSync` 两段式可挂起调用协议

根治旧通道 86.1% 堆分配开销的根本架构改动（涉及 [include/hua/resume.hpp](../../../../include/hua/resume.hpp)、[src/tasks.cpp](../../../../src/tasks.cpp#L179)、VM 调度与原生桥接）：

```cpp
enum class FastInvokeStatus {
    Ready,        // 同步完成，结果已写入 out（0 协程帧、0 Waiter、0 Fiber 切换）
    NeedSuspend,  // 确实需要挂起，转入常规 Routine<Value> 慢路径
};

FastInvokeStatus try_invoke_resumable_fast(
    const StandardFunction& fn,
    const Value* args, std::size_t argc,
    const SourceSpan& span,
    RuntimeContext* context,
    Value& out);
```

- **调用流程**：
  1. VM 与原生桥在进入 `invoke_resumable`（分配 3200B 协程帧 + `NativeFiber` 切换）之前，先调用 `try_invoke_resumable_fast`。
  2. 就绪命中（例如队列非空、信号已到达、非阻塞轮询 `timeout == 0`、已完成 `Task` 的 `await`）直接返回 `Ready`，热路径零协程帧、零 `Waiter`、零调度器往返。
  3. 仅在返回 `NeedSuspend` 时构造协程帧并挂起。
- **关键防退化约束（汲取旧原型 `-9.2%` 教训）**：
  - 慢路径状态转换与快路径探测必须共享同一套内部 `step_locked()` 状态机，且在慢路径进入时仅需一次加锁完成“二次校验 + 注册等待节点”，杜绝两次独立探测再从头执行。

### 5.2 子项 2.2c-2：轻量有界 `Channel<T>` 草案（证据触发后冻结）

若确需引入 `std.channel`，相较已撤回的 v1 做以下收敛：

1. **单句柄模型优先**：先提供单一不可 `clone`（或受控共享引用计数）的 `Channel<T>` 句柄，不急于拆 `Sender<T>`/`Receiver<T>` 双端状态机，减少关闭/半关闭复杂度与类型负担。
2. **仅做有界环形队列（`cap >= 1`）**：优先覆盖异步解耦与背压；`cap == 0` 无缓冲同步汇合作为后续按需扩展，不在首版绑定热路径复杂度。
3. **内置批量收发接口**：除单条 `send`/`recv`/`try_send`/`try_recv` 外，一并提供 `send_batch(ch, items, timeout_ms)` / `recv_batch(ch, max_count, timeout_ms)`，将锁争用、执行配额同步与 `Value` 装箱摊销到批次级别（契合 Hua“热点操作一次原生调用完成”原则）。
4. **严格语义合同**：
   - `close(ch)` 后允许继续排空缓冲区内已提交消息，排空后再返回 `ok(nil)` 或 `closed`；
   - 提交前取消不得造成幽灵交付；提交后取消不得撤回已交付消息；
   - 结构化错误 `std.error.Value`（`domain = "channel"`）。
5. **分层性能门槛**：
   - 立即路径（同线程/缓冲未满未空）：每次操作 **0 个协程帧、0 个等待节点分配**；
   - 批量收发路径（如 64 项/批）：原生 EXE 对比同等带取消/背压 Go 通道耗时比 **≤ 1.20**；
   - 单项逐条收发路径：明确对比“裸 Go”与“等背压/取消/配额 Go”两组基线，如实披露剩余 `Value` 装箱与配额锁占比，不以裸 Go 单项数字一票否决合理设计。

---

## 6. 明确剥离到长期规划的事项（不阻塞 2.2 结项）

以下议题保留在 `HUA-D003` / `HUA-D017` 长期观察，**不作为 2.2 的验收阻塞项**：
- 跨任意嵌套子作用域的树状资源预算继承与自动收紧；
- 语言类型系统级的“传递性不可变共享 / 独占所有权移动”规则；
- Go / Java / Rust / Lua 四语言全矩阵横评（2.2 仅需 Hua 串行、Hua 并发与 Go 同语义对照）。

---

## 7. 执行顺序与里程碑

1. **阶段 2.2a**（当前优先）：落地 A/B/C 基线夹具 → 修复 `TaskRuntime` fail-fast 与已完成记录回收 → 输出实测报告与 CTest 回归。
2. **阶段 2.2b**：基于 A/B 实测数据决定并交付纯 Hua 批处理/流控帮手 → 五路径验收。
3. **阶段 2.2c-1**：落地 `TryFastSync` 两段式协议 → 复测 `std.signal` 与 `Task.await` 热路径收益。
4. **门禁评审**：结合 B 用例与 3.3（连接池/推送）真实需求，裁定是否启动 `2.2c-2`（`std.channel` / `HUAB 39`）；同时 **2.3（DNS/`IPAddr`/`CIDR`）保持独立推进，不被 2.2c 阻塞**。
