# 模块组 3（步骤 3.1～3.4）综合架构与详细设计方案（v2 修订版）

2026-12-07 · 关联 `HUA-D044` / `HUA-D005` / `HUA-D012` / `HUA-D022` / `HUA-D046` / `HUA-D002` / `HUA-D047` · 状态：**修订提案（已吸收 2026-12-07 源码核对评审，待最终确认）**。

本修订版在保留 **“薄 OS 原语 + 纯 Hua 协议/业务层”** 与 **“先 I/O 与 JSON → 再网络 → 最后数据库”** 总体架构的前提下，修正了 4 项 P0 级返工隐患、解耦了 `D046`/`D002`/`D047` 的整阶段阻塞、补齐了各子项边界合同、拆分了 HUAB 版本号，并清除了全部未经实测的性能预测数字。

---

## 0. 核心修订：解除整阶段阻塞与四大 P0 修正

### 0.1 依赖解耦原则
`HUA-D046`、`HUA-D002`、`HUA-D047` 各自只阻塞局部子项，**不再作为三个整阶段的开工前置**：
- **零语言改造即可立刻并行开工**：3.1（`copy_n`、`temp_dir`、`glob`、Level 1 `atomic_write`）、3.2（RFC 6901 Pointer、RFC 7396 Merge Patch、Diff）、3.3（`std.udp`、HTTP 请求体流式入口、基础路由）、3.4（基于现有 ABI v2 的 SQLite 单连接与事务适配）。
- **按需切入的局部前置**：
  - `HUA-D046` 拆为两小片：**片 1（`ByteReader`/`ByteWriter` 接口适配）** 仅阻塞 3.1 `std.bufio`；**片 2（一等函数类型与匿名闭包）** 仅阻塞 3.3 中间件与 3.4 `with_tx`。
  - `HUA-D002`（跨 Task 独占句柄移交 + 协调原语）仅阻塞 3.4 通用数据库连接池与自定义 TCP 池（HTTP 客户端复用改走平台会话 `std.http.Client`，见 3.3）。
  - `HUA-D047`（Native ABI v2.1）不阻塞 3.4 SQLite 适配，仅在实测复制热点后按需落地标量切片与带所有者的返回缓冲。

### 0.2 四项 P0 级防返工修正
1. **ABI v2.1（`HUA-D047`）基于真实基线立项**：现有 ABI v2 `as_bytes` 已支持导出调用期间的只读指针借用；SQLite 的 `SQLITE_TRANSIENT` 是因 `sqlite3_step` 在绑定返回后才读取参数，不可盲目替换为长期借用。必须将**输入借用、驱动保留参数、查询结果交付**分别计量；SQLite 适配先基于 ABI v2 开工，v2.1 聚焦标量切片、跨调用保活或带所有者的返回缓冲，并通过版本/能力协商向后兼容旧插件。
2. **`atomic_write` 拆分为两个明确等级**：
   - **Level 1（原子可见性，首版交付）**：同目录临时文件写入 + `fs.replace` 同卷替换，保证读者只看到完整旧版或新版，**不承诺断电持久**；
   - **Level 2（断电持久性，按需补宿主原语）**：保留排他创建时的文件句柄（消除路径重开竞争窗口）、文件 `fsync` + POSIX 父目录 `fsync` / Windows 可兑现边界，并单列 `fs.durability_unconfirmed`（已替换但持久化确认失败）结果语义。
3. **HTTP 服务端先补真流式请求体入口（`src/http_server.cpp`）**：当前 `read_request` 将整个请求体缓存在 `std::string`。3.3 须先新增“仅解析请求头、交出有边界 `body_reader`（支持 `Content-Length` 与 `chunked`）”的流式入口（保留原 `read_request` 作便捷入口），明确早停时排空或关连接策略、以及升级后连接与预读字节的移交合同；通过大上传窗口内存测试与“握手 + 首帧连续到达”测试后，再在其上实现 Multipart 与 WebSocket。
4. **连接池协调先做极小原型验证（`HUA-D002`）**：`move` 仅改变所有者，跨 Task 等待/借出/归还/取消/活跃子句柄/关池归还的协调必须先用**容量 1 的极小池原型**验证（双 Task 竞争、等待者取消、带活跃子句柄拒绝移交、关池后归还即关，确保任一时刻唯一所有者且连接最终只关闭一次），再据此裁定是否触发后置的 `std.channel`（`2.2c-2`）。

---

## 1. 步骤 3.1：I/O 与文件系统深化（`HUAB 40`）

### 1.1 C++ 薄原语（仅 2 项，`since 40 / HUAB 40`）
- `std.stream.copy_n(dst Writer, src Reader, n int, buf_size int) Result<int, error.Value>`：
  - **明确语义**：最多复制 `n` 字节；提前遇到 EOF 时**成功返回实际已复制字节数**；达到 `n` 字节时**绝不探测第 `n+1` 字节**（区别于现有 `stream.copy` 的超限探测行为）；`n == 0` 立即返回 `ok(0)`，`n < 0` 或 `buf_size <= 0` 返回 `stream.invalid_argument`。
- `std.fs.temp_dir(parent string, prefix string) Result<string, error.Value>`：OS 原子目录创建（POSIX `mkdtemp` / Windows 排他唯一创建）。

### 1.2 纯 Hua SDK 模块（`std/bufio.hua` 与 `fs` 扩展，不升 HUAB）
- **前置片（`HUA-D046` 片 1）**：提供 `interface ByteReader` / `interface ByteWriter` 及 `std.stream.Reader`/`Writer` 薄适配器，使文件、TCP、HTTP、GZIP 与用户自定义内存流均可接入缓冲层。
- **`std.bufio.BufReader`**：
  - 内部维护有界缓冲与读写游标（默认 `8192` 字节）；
  - `read_line(max_bytes int) Result<string?, error.Value>`、`read_until(delim int, max_bytes int) Result<Bytes?, error.Value>`；
  - `peek(n int) Result<Bytes, error.Value>`：首版返回**独立只读 `Bytes`**（避免借用寿命复杂化），`n > cap` 返回 `bufio.buffer_full`；
  - 若实测分配计数证明 `read(max_bytes) -> Bytes?` 存在显著分配热点，再按实测引入 `read_into(mut Buffer)`。
- **`std.bufio.BufWriter`**：
  - `write_bytes(b Bytes) Result<int, error.Value>`、`write_str(s string) Result<int, error.Value>`；
  - `flush() Result<void, error.Value>`：明确返回 `Result`；底层部分写成功后的错误保留未写尾部，后续重试**仅写剩余字节**不重复写出。
- **文件系统工具**：
  - `atomic_write_bytes` / `atomic_write_text`：首版明确标注为 **Level 1 原子可见性**（同目录临时文件 + `fs.replace` + 失败清理临时文件）；Level 2 断电持久按需另补排他句柄与父目录同步原语。
  - `glob(root string, pattern string, max_entries int) Result<[]string, error.Value>`：模式匹配阶段为线性时间无回溯；目录遍历独立计费并设最大节点/深度上限，**默认不跟随符号链接**防循环，返回字典序稳定路径列表。

---

## 2. 步骤 3.2：`std.json` 深化（纯 Hua + CLI 生成器，不升 HUAB）

### 2.1 动态查询、补丁与对比（可零阻塞立即开工）
- **RFC 6901 JSON Pointer**（冻结写入与边界策略）：
  - `pointer_get(doc Json, ptr string) Result<Json?, error.Value>`：空串 `""` 表示根节点；处理 `~1`→`/`、`~0`→`~`；非空指针必须以 `/` 开头否则报 `json.invalid_pointer`；路径不存在返回 `ok(nil)`，路径存在且值为 JSON `null` 返回 `ok(json.null())`（严格区分缺失与 `null`）。
  - `pointer_set(doc Json, ptr string, val Json) Result<Json, error.Value>`：**不自动创建缺失父节点**（父节点不存在报 `json.path_not_found`），数组支持合法下标与末尾追加 `"-"`，越界报 `json.index_out_of_bounds`。
  - `pointer_remove(doc Json, ptr string) Result<Json, error.Value>`：拒绝删除根节点 `""`，缺失报 `json.path_not_found`。
- **严格不吞错的配置读取助手（折中易用性与安全性）**：
  - `get_string_or(doc, ptr, fallback) Result<string, error.Value>` / `get_int_or` / `get_float_or` / `get_bool_or`：**仅当路径缺失或值为 JSON `null` 时返回 `ok(fallback)`**；指针语法非法或字段类型不匹配时明确返回 `Err`（绝不静默吞错）。
  - 配套 `get_int_opt(doc, ptr) Result<int?, error.Value>` 等可选读取，方便区分 `null`/缺失与显式默认值。
- **RFC 7396 Merge Patch 与 Diff**：
  - `merge_patch(base Json, patch Json) Json`：对象成员值为 `null` 表示删除，**顶层 `patch` 为 `null`（或非对象）时直接替换整个文档**，严格符合 RFC 7396。
  - `diff(a Json, b Json) []JsonDiff`：输出确定性路径与 `Added`/`Removed`/`Changed` 差异列表。

### 2.2 编译期结构化编解码（`hua gen json`）
- **输入模型**：不复用裸 parser，而是消费**已完成模块解析与类型绑定的语义模型**（正确处理跨模块类型、别名与字段冲突）。
- **首版范围**：先支持具名结构体（含嵌套结构体、`[]T`、`map[string]T`、`T?` 与基本枚举），生成普通顶层函数 `user_to_json(v User) Json` 与 `user_from_json(j Json) Result<User, error.Value>`（附精确字段路径报错），验证重复生成幂等性与五路径一致；`ToJson`/`FromJson` 泛型约束与匿名解码回调后接。
- **性能验证分两条路径实测**：分别测量 **“Struct → Json 树 → 文本”** 与 **“Struct → Buffer 直出 JSON 文本”** 的耗时与分配次数；若中间树构造成本占主导，生成器直接输出 `write_json(v, mut buf)` 直写路径。

---

## 3. 步骤 3.3：应用层网络库扩展（`HUAB 41`，独立版本不与 3.1 混用）

### 3.1 C++ 薄原语（`since 41 / HUAB 41`）
1. **`std.udp`**（5 函数）：`bind`、`send_to`、`recv_from`、`local_port`、`close`。
   - **明确合同**：支持零长度数据报；`recv_from` 返回 `Datagram{data Bytes, addr string, port int, truncated bool}` 显式报告缓冲截断；`close` 唤醒阻塞等待者并返回 `udp.closed`；等待通过非阻塞调度 + 独立阻塞/事件机制推进，**单 worker 下必须验证另一计算任务可正常推进**（不可在计算 worker 上裸调阻塞 `poll`/`WSAPoll`）。
2. **HTTP 服务端流式请求入口（`src/http_server.cpp`）**：
   - 新增 `http.read_request_head(reader, max_head_bytes, max_headers, timeout_ms) Result<IncomingHead, error.Value>`，返回头部信息 + 有边界的 `body_reader`（支持 `Content-Length` 与 `chunked` 流式解码）；保留原 `http.read_request` 作便捷入口。
   - 明确策略：业务未读完请求体即提前返回时，若剩余字节 `<= 4096` 可选排空复用，否则**强制关闭连接**（绝不污染下一条 Keep-Alive 请求）；支持 `upgrade` 后交出含预读残余字节的复合 `Reader` 与底层 `Writer`。
3. **HTTP 客户端会话复用（`std.http.Client`，替代纯 Hua TCP 重造 TLS 池）**：
   - 现有 `std.http` 在 Windows 走 WinHTTP、Linux 走 libcurl，两者底层均原生支持 HTTPS + Keep-Alive 连接池；
   - 提供可关闭的 `std.http.Client` 会话句柄（Windows 复用 `HINTERNET` Session，Linux 复用有界 `CURL*` 句柄池），天然支持 HTTPS/证书校验与连接复用；仅对可重放 `Bytes` 正文的幂等请求允许断连重试一次，**流式不可重放请求体严禁自动重试**。
4. **WebSocket 握手摘要**：在 `std.crypto` 补 1 项 `sha1(Bytes) Bytes`（仅用于 RFC 6455 握手，文档明确标注不应用于安全哈希）。

### 3.2 纯 Hua 应用层协议（不升 HUAB）
- **`std.web`（基础路由可先行，中间件待 `HUA-D046` 片 2）**：
  - Radix 压缩前缀树路由（`/users/:id`、`*filepath`、路由组、构建期冲突报错）；
  - 中间件洋葱模型与内置 `logger`/`cors`/`timeout`/`body_limit`；`recover` 需先冻结“可捕获运行时诊断子集、Task 取消继续向上传播、响应头已发出后的收尾策略”后再启用；
  - 流式 `multipart(body_reader, boundary, max_bytes)`（直接消费有边界 `body_reader`，大上传峰值内存受窗口控制）、`form`、`cookie` 与联动 `std.signal` 的 `serve_graceful`。
- **`std.ws`（待 HTTP 升级边界与预读字节用例验收后接入）**：
  - 严格覆盖 RFC 6455：客户端 CSPRNG 随机掩码、分片重组中穿插控制帧（`Ping`/`Pong`/`Close`）、单消息总量上限与关闭握手；
  - 首版交付 **`ws://`**（架在 `std.tcp` + HTTP 升级流之上）；`wss://` 需可接管的客户端/服务端 TLS 双向流，单列后续。

---

## 4. 步骤 3.4：统一 `std.sql` 与数据库驱动（`HUA-D022`）

### 4.1 统一抽象层 `std.sql`（纯 Hua SDK 模块）
- **补齐完整 `RawConn` 与游标生命周期合同**：
  ```hua
  pub interface Driver {
      fn open(dsn string, timeout_ms int) Result<RawConn, error.Value>
  }
  pub interface RawConn {
      mut fn exec(sql string, params []SqlValue, timeout_ms int) Result<ExecResult, error.Value>
      mut fn query(sql string, params []SqlValue, timeout_ms int) Result<RawRows, error.Value>
      mut fn begin(timeout_ms int) Result<void, error.Value>
      mut fn commit(timeout_ms int) Result<void, error.Value>
      mut fn rollback(timeout_ms int) Result<void, error.Value>
      mut fn reset_session(timeout_ms int) Result<void, error.Value>
      mut fn ping(timeout_ms int) Result<void, error.Value>
      fn is_broken() bool
      mut fn close() Result<void, error.Value>
  }
  pub interface RawRows {
      fn columns() []string
      mut fn next(timeout_ms int) Result<bool, error.Value>
      fn row() Row
      mut fn close() Result<void, error.Value>
  }
  ```
- **事务与行安全合同**：
  - `with_tx` 严禁回调将 `Tx` 或活跃 `RawRows` 带出作用域；回调返回 `err` 时执行 `rollback`，若回滚失败或 `is_broken()` 为真，连接**直接标记丢弃不回池**；
  - **单列 `sql.commit_unknown` 错误码**：当提交网络响应丢失、无法确认数据库是否已提交时，**绝不伪装成确定回滚**，防止业务错误重试造成重复写入；
  - `Row.int_by(name)` / `string_by` / `opt_int_by` / `bytes_by` 明确标注为**运行时类型校验**（类型不匹配返回 `sql.type_mismatch`）。
- **占位符策略**：**保留驱动原生占位符**（SQLite `?`、PostgreSQL `$1`、MySQL `?`），不做脆弱的全局 `?`→`$1` 字符串重写（避免破坏 PostgreSQL `?` 运算符与 `$$...$$` dollar-quoted 字符串）；如需可移植查询，后续另定义受限命名参数模板由各驱动显式编译。

### 4.2 连接池与驱动分步交付
1. **单连接先行**：先基于现有 ABI v2 将 `packages/sqlite` 适配到 `std.sql.Driver`（验证 `open → bind → query → rows.close → begin/commit/rollback` 单连接闭环，不等待 `HUA-D002` 或 `HUA-D047`）。
2. **通用连接池**：复用 `HUA-D002` 极小池原型验证通过的配额/等待/租约协调器，按连接健康检查与 `reset_session` 归池。
3. **ABI v2.1 与多驱动**：实测 SQLite 绑定与大 `BLOB` 查询复制热点后冻结 `HUA-D047`（ABI v2.1 标量切片/带所有者返回缓冲 + 能力协商，保持旧 ABI v2 插件可加载），再接入 `packages/postgres`（`libpq` `PQexecParams`）与 `packages/mysql`（`mariadb-connector-c` 预编译协议）。

---

## 5. 修订后的三阶段实施顺序、HUAB 版本与验收指标

| 阶段 | 并行/先后切片 | HUAB 版本 | 关键放行证据（实测，不预估倍数） |
|---|---|---|---|
| **阶段 1 · 数据路径** | 并行启动：(a) `copy_n` + `temp_dir`；(b) JSON Pointer / Merge Patch / Diff；(c) `HUA-D046` 片 1（流接口适配）→ `std.bufio` / `glob` / Level 1 `atomic_write`；(d) `hua gen json`（语义模型 + 普通函数） | `HUAB 40`（仅 3.1 新增原语） | 自定义流验证短读/部分写重试/EOF/取消；JSON 边界与宿/自举一致；对比“中间树”与“Buffer 直出”实测耗时与分配计数；旧宿主拒绝 `HUAB 40` 报 `E6002` |
| **阶段 2 · 网络与所有权** | 并行启动：(a) `std.udp` + HTTP 流式请求头/体入口 + `std.http.Client` 会话复用 + `std.web` 基础路由；(b) `HUA-D046` 片 2（一等函数/闭包）→ 中间件；(c) `HUA-D002` 极小连接池原型（容量 1 竞争/取消/子句柄/关池）→ 裁定是否触发 `std.channel`；(d) HTTP 升级验证后接 `std.ws`（`ws://`）与 Multipart | `HUAB 41`（仅 3.3 新增原语，与 3.1 严格分版本） | 单 worker 下 UDP 等待不阻塞其他任务；大上传峰值内存随窗口受控；“握手+首帧连续到达”零字节丢失；所有取消路径连接恰好归还或关闭一次；旧宿主拒绝 `HUAB 41` 报 `E6002` |
| **阶段 3 · 数据库生态** | (a) SQLite 单连接 + 事务适配 `std.sql.Driver`（可提前至阶段 2 验证接口，用现有 ABI v2）；(b) 接入通用连接池；(c) 基于实测热点冻结 ABI v2.1（`HUA-D047`）；(d) 交付 `packages/postgres` 与 `packages/mysql` | 驱动为外部包，不升核心 HUAB（ABI v2.1 独立能力协商） | 事务/游标未关/回滚失败丢弃/`commit_unknown`/坏连接测试全过；旧 ABI v2 插件零修改可加载；新增借用在 `step`/`reset`/`finalize`/Task 退出时均证明生命周期安全 |

> **性能基线口径**：本文不预设任何未经实测的加速倍数。既有 `6,244.6 req/s` 仅作为 Linux 8 路并发 400 请求的 HTTP/1.1 传输层基线；每项新模块交付时须在同输入、同并发、同清理条件下单独报告源码 VM、HUAB 与原生 `--release` 的真实耗时、分配次数与峰值内存。
