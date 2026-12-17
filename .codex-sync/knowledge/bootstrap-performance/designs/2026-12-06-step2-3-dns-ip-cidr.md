# 2.3 网络底层基础（DNS + `IPAddr` / `CIDR`）详细设计提案

2026-12-06 · 关联 `HUA-D012` / `HUA-D044` · 状态：**详细设计提案（待用户评审确认，尚未实现）**。

本提案覆盖[4 组 13 步路线](../../../../docs/标准库设计与实现路线.md)中的 **步骤 2.3**：在保持小核心与三层归属的前提下，为 `std.tcp`、`std.http` 及后续 3.3（UDP / HTTP 路由 / 连接池 / WebSocket）补齐跨平台（Windows x64 + Linux x86_64）的 IP/CIDR 运算与 DNS 解析能力。

---

## 1. 模块拆分与命名方案

采用**“纯 Hua 值计算 + 极薄 C++ OS 原语”**双模块拆分，而非单一重型 C++ `std.net`：

| 模块 | 归属与位置 | HUAB 版本 | 职责 |
|---|---|---|---|
| **`std.ip`** | 纯 Hua SDK 模块（`std/ip.hua`） | **不升 HUAB** | `IpAddr`、`Cidr`、`SocketAddr` 值类型解析、规范化格式化、位掩码/网段包含/重叠判断、地址分类（loopback/private/link-local/multicast/global，直接支持 SSRF 防护） |
| **`std.dns`** | C++ 内建薄原语（`src/dns_stdlib.cpp` + `selfhost/stdlib_manifest.json`） | **`since 39 / HUAB 39`** | 4 个 OS 名字解析原语（`lookup_host`、`lookup_v4`、`lookup_v6`、`reverse_lookup`），接入独立有界阻塞池、超时、Task 取消与 `TryFastSync` 字面量直通快路径 |

### 为什么拆为 `std.ip` + `std.dns`

1. **零运行时耦合**：`std.ip` 纯数学与字符串解析完全不依赖 OS 网络栈，离线环境与单测可 100% 确定性运行，且不增加 C++ 运行时体积。
2. **与现有 `std.tcp` 无缝衔接**：`std.tcp.listen`/`connect` 当前接收数字 IP `string`；`std.dns.lookup_*` 直接返回规范化数字 IP `[]string`，既可直接喂给 `std.tcp.connect`，也可经 `std.ip.parse` 做网段/私网策略校验后再建连。
3. **后续扩展清晰**：3.3 引入 UDP Socket 时按同风格提供 `std.udp`，不把无状态值计算、同步 DNS 与有状态套接字混入同一巨型模块。

---

## 2. `std.ip` 精确接口合同（纯 Hua SDK 模块）

使用 `import std.ip as ip`。所有类型均为**不可变纯值结构体**，支持 `==`/`!=` 比较与零拷贝跨 Task 传递，无资源句柄、无需 `close`。

### 2.1 公开类型

```hua
pub enum Family {
    V4
    V6
}

# 内部采用固定标量表示（is_v6 bool + 4 个无符号 32 位段 w0..w3，存入 int 低 32 位），
# IPv4 时 w0=w1=w2=0，w3 存 32 位大端地址；IPv6 时 w0..w3 存 128 位大端地址。
pub struct IpAddr { ... }

# 规范化网段：保存原始地址/网络地址与前缀长度（IPv4: 0..32，IPv6: 0..128）
pub struct Cidr { ... }

# IP + 端口（0..65535），便于统一处理 "127.0.0.1:8080" 与 "[::1]:8080"
pub struct SocketAddr {
    addr IpAddr
    port int
}
```

### 2.2 构造、解析与格式化

| 签名 | 语义与边界 |
|---|---|
| `pub fn parse(text string) Result<IpAddr, error.Value>` | 严格解析 IPv4 或 IPv6 文本（不自动裁剪空白，不接受 `%zone` 区域标识符与端口） |
| `pub fn parse_v4(text string) Result<IpAddr, error.Value>` | 仅接受规范点分十进制 IPv4 |
| `pub fn parse_v6(text string) Result<IpAddr, error.Value>` | 仅接受 RFC 4291 IPv6（含 `::` 压缩与末尾嵌入式 IPv4 如 `::ffff:192.0.2.1`） |
| `pub fn from_v4(a int, b int, c int, d int) Result<IpAddr, error.Value>` | 各段须在 `0..255`，否则返回 `ip.invalid_address` |
| `pub fn from_bytes(raw Bytes) Result<IpAddr, error.Value>` | 长度必须为 `4`（IPv4）或 `16`（IPv6），大端网络字节序 |
| `pub fn IpAddr.to_string() string` | IPv4 输出标准点分十进制；IPv6 严格按 **RFC 5952** 输出（小写十六进制、压缩最长且≥2段的连续零段、等长取最左、`::ffff:a.b.c.d` 按嵌入式 IPv4 格式） |
| `pub fn IpAddr.to_bytes() Bytes` | 返回 4 字节（IPv4）或 16 字节（IPv6）大端 `Bytes` |
| `pub fn IpAddr.family() Family` | 返回 `Family.V4` 或 `Family.V6` |
| `pub fn IpAddr.is_v4() bool` / `is_v6() bool` | 协议族判断 |
| `pub fn IpAddr.to_v4_mapped() IpAddr` | IPv4 → `::ffff:a.b.c.d`；已是 IPv6 则原样返回 |
| `pub fn IpAddr.unmap() IpAddr` | 若为 `::ffff:0:0/96` 则还原为 IPv4，否则原样返回 |
| `pub fn IpAddr.compare(other IpAddr) int` | 确定性全序（IPv4 排在 IPv6 之前，同族按大端无符号位序返回 `-1`/`0`/`1`） |

**严格安全解析规则（防 SSRF / 解析歧义）**：
- IPv4 **拒绝前导零**（如 `010.0.0.1`、`127.0.0.01`，防止与 C `inet_aton` 八进制解析产生安全分歧；仅允许单个 `0`）。
- IPv4 **拒绝简写形式**（如 `127.1`、`2130706433` 整数形式）与 `+` 符号。
- IPv6 拒绝多个 `::`、超 8 组、超 4 位十六进制、非法字符及 `%eth0` Zone ID（Zone ID 与主机接口强绑定，首版明确报 `ip.unsupported_zone`）。

### 2.3 地址分类谓词（服务端/SSRF 防护核心）

| 方法 | 覆盖范围（严格按 IANA / RFC） |
|---|---|
| `IpAddr.is_unspecified() bool` | `0.0.0.0`、`::` |
| `IpAddr.is_loopback() bool` | `127.0.0.0/8`、`::1` |
| `IpAddr.is_private() bool` | `10.0.0.0/8`、`172.16.0.0/12`、`192.168.0.0/16`、`fc00::/7`（ULA） |
| `IpAddr.is_link_local() bool` | `169.254.0.0/16`、`fe80::/10` |
| `IpAddr.is_multicast() bool` | `224.0.0.0/4`、`ff00::/8` |
| `IpAddr.is_documentation() bool` | `192.0.2.0/24`、`198.51.100.0/24`、`203.0.113.0/24`、`2001:db8::/32` |
| `IpAddr.is_shared() bool` | `100.64.0.0/10`（CGNAT，RFC 6598） |
| `IpAddr.is_global() bool` | 非未指定/回环/私网/链路本地/多播/文档/CGNAT/保留段（含 `::ffff:0:0/96` 拆包后检查，防 IPv4-mapped 绕过私网拦截） |

### 2.4 `Cidr` 网段操作

| 签名 | 语义与边界 |
|---|---|
| `pub fn parse_cidr(text string) Result<Cidr, error.Value>` | 解析 `addr/prefix`（如 `10.0.0.1/24`、`2001:db8::/32`）；`prefix` 拒绝前导零（除 `0`）且须在 `0..32`（v4）或 `0..128`（v6）；**允许主机位非零**（与 Go `netip.ParsePrefix` 一致，保留 `addr()` 并通过 `masked()` 规范化） |
| `pub fn parse_cidr_strict(text string) Result<Cidr, error.Value>` | 同上，但要求主机位必须全为 `0`，否则返回 `ip.non_zero_host_bits` |
| `pub fn cidr_from(addr IpAddr, prefix int) Result<Cidr, error.Value>` | 显式构造并校验前缀范围 |
| `pub fn Cidr.addr() IpAddr` | 返回构造时地址 |
| `pub fn Cidr.prefix_len() int` | 返回前缀长度 |
| `pub fn Cidr.masked() Cidr` | 将主机位清零后的规范网段 |
| `pub fn Cidr.network() IpAddr` | 返回网段起始地址（主机位全 `0`） |
| `pub fn Cidr.broadcast() IpAddr` | 返回网段末地址（主机位全 `1`） |
| `pub fn Cidr.contains(addr IpAddr) bool` | 同协议族且前 `prefix` 位相等返回 `true`（跨 v4/v6 默认 `false`，不做隐式映射） |
| `pub fn Cidr.overlaps(other Cidr) bool` | 同协议族且两网段存在交集返回 `true` |
| `pub fn Cidr.to_string() string` | 输出 `<addr.to_string()>/<prefix>` |

### 2.5 `SocketAddr` 辅助

| 签名 | 语义与边界 |
|---|---|
| `pub fn parse_socket_addr(text string) Result<SocketAddr, error.Value>` | 解析 `1.2.3.4:80` 或 `[2001:db8::1]:443`；拒绝裸 IPv6 加端口、缺端口或端口越界（`0..65535`） |
| `pub fn SocketAddr.to_string() string` | IPv4 输出 `a.b.c.d:port`，IPv6 输出 `[addr]:port` |

---

## 3. `std.dns` 精确接口合同（C++ 内建原语，`HUAB 39`）

使用 `import std.dns as dns`。引用任何函数需要 `HUAB 39`。

### 3.1 公开函数（4 项）

| 函数签名 | 语义 |
|---|---|
| `dns.lookup_host(host string, timeout_ms int) Result<[]string, std.error.Value>` | 同时解析 `AF_UNSPEC`（IPv4 + IPv6），返回去重、规范化数字 IP 字符串列表 |
| `dns.lookup_v4(host string, timeout_ms int) Result<[]string, std.error.Value>` | 仅解析 `AF_INET`（IPv4），返回去重规范化 IPv4 列表 |
| `dns.lookup_v6(host string, timeout_ms int) Result<[]string, std.error.Value>` | 仅解析 `AF_INET6`（IPv6），返回去重规范化 IPv6 列表 |
| `dns.reverse_lookup(ip string, timeout_ms int) Result<string, std.error.Value>` | 对数字 IP 执行 PTR 反向解析（`getnameinfo(..., NI_NAMEREQD)`），返回主机名 |

### 3.2 输入约束、快路径与结果确定性

1. **参数范围与校验**（不合法时**不触发网络调用**，同步返回 `Err`）：
   - `timeout_ms` 须在 `1..86400000`（与 `std.tcp` 完全一致），否则返回 `dns.invalid_argument`。
   - `host` 须非空、长度 `<= 253` 字节、不含 `\0` / 空白 / 控制字符 / `:` / `/` / `?` / `#`（防止把 URL 或 `host:port` 误传入）；允许末尾单个根点 `.`（按 RFC 1035）。单标签长度 `<= 63`。
   - `reverse_lookup` 的 `ip` 必须通过严格数字 IP 校验（拒绝主机名与 `%zone`），否则返回 `dns.invalid_argument`。
2. **数字 IP 字面量直通快路径（0 阻塞线程、0 网络 I/O）**：
   - `lookup_host` / `lookup_v4` / `lookup_v6` 收到已是合法数字 IP 的 `host` 时（如 `"127.0.0.1"` 或 `"::1"`）：
     - 若协议族匹配，不进入阻塞线程池、不调用 OS `getaddrinfo`，经 `TryFastSync` 直接返回单元素规范列表 `[canonical_ip]`；
     - 若协议族冲突（例如对 `"::1"` 调 `lookup_v4`），直接返回 `dns.not_found`。
3. **去重、保序与上限**：
   - 保持 OS 返回顺序（尊重系统 RFC 6724 地址选择优先级），按规范数字字符串去重；
   - 结果条目上限 `64`（超过时截断保留前 64 条，避免恶意 DNS 响应放大内存）；
   - `getaddrinfo` 返回空列表时统一归为 `dns.not_found`（成功时保证 `len(addrs) >= 1`）。
4. **不在首版范围内的能力（明确边界）**：
   - 不包含自定义上游 DNS 服务器（直发 UDP 53 报文）、SRV/TXT/MX/CNAME 原始记录查询、应用层进程内 DNS 缓存与 DNS-over-HTTPS（均依赖后续 3.3 UDP 或独立纯 Hua DNS 协议包按需扩展）。

---

## 4. 双端实现、超时与取消合同

### 4.1 阻塞隔离与独立 DNS 线程池

POSIX `getaddrinfo`/`getnameinfo` 与 Windows 同步 `getaddrinfo`/`getnameinfo` 均可能阻塞数秒至数十秒且不支持 `poll`/`IOCP` 中断。为避免慢 DNS 拖死计算线程或饿死文件/TCP 阻塞池：

- **独立有界 DNS 阻塞工作池**（与文件/TCP 阻塞池解耦，按需启动，默认上限 `min(16, max(4, cpu*2))`，最大在途排队数 `256`，超载返回 `dns.busy`）。
- **Task 集成与 `TryFastSync`**：
  - 在 `Task` 外部同步调用时，在调用线程等待带 `deadline` 的共享结果状态；
  - 在 `async fn` / `Task` 内调用时，接入 `TaskRuntime` 挂起与唤醒机制（字面量直通与参数错误经 2.2c-1 `TryFastSync` 零挂起立即返回），挂起期间不占用计算 worker；
  - 支持 `taskgroup` 取消、`task.timeout` 与显式 `timeout_ms` 取最小截止时间。
- **超时与取消的严格行为**：
  - 达到 `deadline` 或收到 Task 取消信号时，调用方 Task **立即唤醒**并返回 `dns.timeout` 或 `dns.canceled`（取消优先于超时检查）；
  - 后台尚未返回的 OS `getaddrinfo` 线程通过 `std::shared_ptr` 持有状态并在自然完成后静默丢弃结果（**绝不取消阻塞线程自身或泄漏内存**）；
  - **Windows 进阶优化（可选）**：后续可按需切换 `GetAddrInfoExW` + `GetAddrInfoExCancel` 实现 OS 级真取消，对外合同完全不变。
- **平台初始化**：Windows 复用 `tcp_socket.cpp` 同款进程级 `WSAStartup` 守卫；Linux/POSIX 直接调用 glibc `getaddrinfo`/`getnameinfo`。

---

## 5. 错误域与错误码合同

所有可恢复失败均返回 `Result<T, std.error.Value>`（不抛未捕获运行时异常；仅参数类型错误保留宿主 `E4003`）。

### 5.1 `ip` 错误域（`std.ip`）

| `domain` | `code` | 触发条件 |
|---|---|---|
| `"ip"` | `"invalid_address"` | IPv4/IPv6 格式错误、前导零、段越界、`from_bytes` 长度不为 4/16 |
| `"ip"` | `"unsupported_zone"` | IPv6 包含 `%zone` 区域标识符 |
| `"ip"` | `"invalid_cidr"` | CIDR 缺少 `/`、地址非法或前缀长度越界 |
| `"ip"` | `"non_zero_host_bits"` | `parse_cidr_strict` 遇到主机位非零 |
| `"ip"` | `"invalid_socket_addr"` | `SocketAddr` 缺少端口、IPv6 未加 `[]` 或端口不在 `0..65535` |

### 5.2 `dns` 错误域（`std.dns`）

| `domain` | `code` | 映射来源（Windows Winsock / Linux `EAI_*`） |
|---|---|---|
| `"dns"` | `"invalid_argument"` | `host` 空/超长/含非法字符、`timeout_ms` 越界、`reverse_lookup` 非数字 IP |
| `"dns"` | `"not_found"` | Linux `EAI_NONAME` / `EAI_NODATA`；Windows `WSAHOST_NOT_FOUND` / `WSANO_DATA`；空结果或字面量协议族不匹配 |
| `"dns"` | `"temporary"` | Linux `EAI_AGAIN`；Windows `WSATRY_AGAIN`（可重试的临时解析失败） |
| `"dns"` | `"timeout"` | 超过 `timeout_ms` 或 `task.timeout` 截止时间 |
| `"dns"` | `"canceled"` | 所属 `Task` / `taskgroup` 被取消 |
| `"dns"` | `"busy"` | DNS 阻塞工作池达到最大在途排队上限 |
| `"dns"` | `"io"` | 其他系统级故障（`EAI_FAIL`、`EAI_SYSTEM`、`EAI_MEMORY` 等，附底层 `gai`/`winsock`/`errno` 原始码） |

---

## 6. 验收计划与双端门禁

1. **单源合同与四路径一致**：
   - `selfhost/stdlib_manifest.json` 登记 `std.dns`（4 函数，`since 39`），运行 `tests/tools/sync_stdlib_contract.py` 并通过 `stdlib_contract` CTest；
   - `std/ip.hua` 纳入 SDK 清单（`scripts/package-windows-sdk.py` 与 `scripts/package-linux-sdk.sh`）。
2. **离线确定性五路径测试（`tests/net_step2_3_tests.py`）**：
   - **AST / Register VM / Host HUAB 39 / Selfhost HUAB 39 / Native `--release`** 五路径一致；
   - `std.ip` 全量矩阵：RFC 5952 压缩边界、IPv4 前导零/简写拒绝、IPv4-mapped `::ffff:127.0.0.1` 的 `unmap`/`is_global` 防绕过、CIDR `contains`/`overlaps`/`network`/`broadcast`/`parse_cidr_strict`、`SocketAddr` IPv4/IPv6 往返；
   - `std.dns` 离线可重复用例：数字 IP 字面量直通（v4/v6/跨族 `not_found`）、`"localhost"` 解析与回连本机 `std.tcp.listen`、`reverse_lookup("127.0.0.1")`、非法参数拦截、`taskgroup` 取消与 `timeout_ms` 响应时间验证（取消不等待慢解析完成）。
3. **双端验证**：Windows 11 x64（含 `huaBin/` 同步与 CTest 回归）+ Ubuntu Linux x86_64 实跑通过。

---

## 7. 待用户确认的 3 个设计拍板点

1. **模块拆分**：是否确认拆为 **`std.ip`（纯 Hua）+ `std.dns`（C++ 薄原语，HUAB 39）**（而非合并为一个 `std.net`）？
2. **IPv6 `%zone` 与 `parse_cidr` 默认行为**：
   - 首版明确拒绝 IPv6 `%zone`（报 `ip.unsupported_zone`），避免跨平台接口名歧义；
   - `parse_cidr("10.0.0.5/24")` 默认允许主机位非零（同时提供 `parse_cidr_strict` 与 `.masked()`）。
3. **`std.dns` 返回类型**：`lookup_*` 直接返回规范数字 IP `[]string`（与现有 `std.tcp.connect` 零转换对接，按需再 `ip.parse`），是否满意？
