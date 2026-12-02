# P1 整体验收工作记录

Windows 本地工作区，参考版为 HUA-D040 修复后的宿主。此记录保留基线、迭代结果和未通过的验证。受控子进程首次达到 600 秒即停止该链路并保留所处阶段。

## 完成的实现

- C04 的双站点来源使用可逆整数键，小范围之外保持精确文本键。单站点加多站点的结果按原始输入记忆。调用点字段投影合并重复映射查询。
- AST 节点访问重用 List 查询的边界检查，保留无效节点诊断。类型流分支转移彼此隔离的环境映射，合并只写入收窄结果实际变化的绑定。自举闭环正在覆盖这两项。
- 标量扁平 Map 的存在查询、取值和带默认值读取直接访问现有表，保留有序迭代和删除时的通用行为。可证明由计数变量产生不同键的原生循环预估容量。
- 固定文本 Buffer 的直线计数循环核对整体预算和容量，在原生循环完成后按序批量提交文本。变长写入保留回退保护。单字节分隔符的字符串拆分直接生成目标序列，ASCII UTF-8 验证采用按字扫描。
- Windows 的默认与 compiler 调用预算提高到 1024。寄存器按稳定分段扩容，方法级 JIT 按可用原生栈选择执行路径，发布运行时保存对应调用轨迹。其他平台仍按原配置。

## 已测量的结果

首轮 16 模块冻结输入 C04 来源改造生成相同产物，VM 步数由 868,695,635 降至 866,973,294。墙钟 130.313 → 167.003 秒，候选样本与宿主构建有重叠，不能作为正式 A/B。检查确认 maps.get_or、has 和索引会把标量扁平 Map 转成通用节点表，已修复。

Map 与 Buffer 均采用相同工作量的 C++ Clang -O2 对照。每模式 3 次进程，每次 12 轮去掉前 2 轮，取 30 个样本的中位数。输出和 3 条 VM 路径的预算步数一致。

| 工作量 | 参考宿主 | 候选宿主 | C++ | 候选 / C++ |
|---|---:|---:|---:|---:|
| 10 万整数键插入与命中读取 | 21.527 ms | 10.146 ms | 8.689 ms | 1.168 |
| 10 万次固定文本写入并拆分 | 10.918 ms | 3.028 ms | 2.999 ms | 1.010 |

原始证据位于 Hua 项目下的 tests/artifacts/p1-integrated-nrtuksz1 与 tests/artifacts/p1-final-stage。

## v3 纯净交错 A/B 与 `fork_values` 撤回结论

在冻结 16 模块输入上对 `MapEntries::copy_values` + `types.hua` `fork_values` 进行了无并发构建干扰的 2 组交错对照（`v3-ab.json`），全部 4 次输出逐字节一致（`d1ccd905...`）：

| 样本 | 墙钟（秒） | VM 步数 |
|---|---:|---:|
| `v3-cand-1` / `v3-cand-2` | `174.906` / `186.243`（均值 `180.575`） | `854,144,888` |
| `v3-ref-1` / `v3-ref-2` | `168.246` / `185.313`（均值 `176.780`） | `868,695,635` |

结论：减少 1,455 万步（`-1.68%`）在热波动区间内未带来可复现墙钟收益。根因是 `types.hua` 的 `fork_values` 经由 `maps.merge` 仍逐项执行 `copy_value` 且仅覆盖约 11% 的阶段占比，而 99.1% 的自举步数仍执行在通用 `RegisterVM` 解释器中。收口时已撤回 `fork_values`（保留 `MapEntries::copy_values`、标量 Map 读取快径、分支句柄转移与变更写回过滤、C04 来源/调用点优化与 AST 边界复用）。

## P1 收口与 `huaBin/` 同步验收

- 使用独立副本（`tests/artifacts/p1-final-stage`）完成全量重装配：更新 `hua.exe`、`libhua_semantics.a`、`libhua_frontend.a`、运行时头与预编译头 PCH、4 份修改的 `selfhost/*.hua` 源码、种子 `compiler.huab`，并经新 SDK 重建 `hua-generator.exe`（`20ab91e8...`）与 `hua-archive.exe`（`de6ec45a...`）。
- 三路径深递归校验（`deep-scalar` `down(500)`、`deep-record` `down(1022)`、`deep-overflow` `down(1023)` 触发 `E4099 (1024)`）在 `interpret` / `run` / `run --release` 全部通过。
- 新 16 模块 `selfhost/` 达成完整不动点：初始种子 == 原生 `C2`（`34.757 s`）== VM `C3`（`147.203 s`，`863,138,598` 步，`peak_calls 53`，`call_depth_limit 1024`，`native_loop_deopts 0`），三者 SHA-256 均为 `c1275b1d98836eeb51df3d7149be64691d98e6e4521f73919a3509cbeb221f03`。
- 同步 22 份文件至 `huaBin/` 后复验：`huaBin/manifest.json` 全部 97 项文件大小与 SHA-256 核对通过；`register_vm_tests.py huaBin/bin/hua.exe` **66/66** 通过；CTest `register_vm`、`huac_cache`、`stdlib_contract` **3/3** 通过。
