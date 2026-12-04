# 已确定决定与当前方案

2026-12-04 实施步骤 1.6。`@bench` 使用 VM 独立选择与计时，模块初始化在计时之外。格式化通过自举 parser 验证输入并复核输出记号，写回必须显式指定。Windows SDK 预装格式化 HUAB。[验收](knowledge/bootstrap-performance/runs/2026-12-04-step1-6-bench-fmt.md)

2026-12-04 实施步骤 1.5。TOML 采用只读值视图和构造接口，INI 的文档编辑显式要求 `mut`。两模块接收 UTF-8 字符串，由调用方组合文件读写，保留语义和顺序并规范化输出。SDK 新增源码模块，归档版本继续按使用能力选择。[合同与验证](knowledge/bootstrap-performance/runs/2026-12-04-step1-5-config.md)

2026-12-04 实施步骤 1.4。`std.cli` 作为 SDK 源码模块交付，解析器与匹配视图公开只读接口，应用负责传入 argv 和映射进程退出码。解析只遍历命中的层级，默认值延迟读取。Windows 五路径已验证。[合同](../docs/标准库与内建接口.md#stdcli)

2026-11-25 用户确认将主线从自举提速转向实际应用开发，采纳三层划分（语言核心 / `std.*` 通用接口 / 可选外部包），并确定五步实施顺序：1. 交付第一个仓库外多包 CLI（先建逐接口覆盖表，首批只补样例所需参数/文本/文件/JSON/错误处理，冻结本地路径依赖、包身份、同名冲突、`std.*` 保留名与循环导入诊断）→ 2. 建立可重复构建与单一权威标准库双端合同（传递依赖与原生依赖入 N3 缓存，分批补齐标准库）→ 3. 用 SQLite 验收首个同步原生扩展包（明确字节借用/复制、句柄代次、重复关闭、错误传递与随包 DLL 发布）→ 4. 并行推进 `Reader/Writer` 流式 I/O 与 HTTPS 客户端（早于通用 TCP/UDP 与 Server）→ 5. 由真实应用推动 CSV/正则/压缩、流式子进程与 Python Bridge 装配。用户选择立即启动第 1 步；标准库对齐作为持续规则，每个里程碑坚持“用 Hua 自我完善”。[总规划](../docs/设计决策与未决事项.md#hua-owned-toolchain) · [逐接口覆盖表](knowledge/bootstrap-performance/designs/2026-11-25-stdlib-coverage-matrix.md)

2026-11-25 用户确认后续 Git 提交包含 `huaBin/`（`.gitignore` 取消忽略 `/huaBin/` 并放行 `/huaBin/**/*.huab`，防止跨机更新 SDK 时新增模块或 `.huab` 被静默漏提）。C04 白盒单测通过夹具派生层适配 `origin_pool`，保持生产编译器零修改与实验分支 `--source` 兼容。[记录](knowledge/bootstrap-performance/runs/2026-11-25-p0-c04-tests-and-huabin.md)

2026-11-24 Windows 原生直跑使用 hua run --release 复用发布驱动，临时 EXE 使用当前工作目录和终端句柄运行，保留程序参数与退出码。[记录](knowledge/bootstrap-performance/runs/2026-11-24-local-run.md)


2026-11-24 N3.5 对最多两个源码模块且不超过 256 个 Core 节点的程序合并生成 C++。标量范围采用独立运行时，完整运行时以真实依赖清单核对可搬移 PCH。编译、链接和生成器以分组 NTFS 快照确定身份。[实测](knowledge/bootstrap-performance/runs/2026-11-24-n3-5-windows-release.md)


2026-11-23 N3.4 使用每单元的生成实现和接口摘要复用对象，显式启动单元保持 C05 顺序。缓存未整次命中时保留全程序能力与类型分析。[记录](knowledge/bootstrap-performance/runs/2026-11-23-n3-module-objects.md)



2026-11-23 N3.3 发布缓存以生成器实际读取的源码与解析路径为准，用 Windows 本地 NTFS 文件标识及变更时间核对 SDK 搜索目录。源码与产物按 SHA-256 校验。对象仍以完整 C++ 翻译单元为粒度。

2026-11-23 Windows 原生发布 SDK 定位由安装目录决定，发布编排由 Hua HUAB 驱动负责，原生生成器、Clang/lld 分阶段执行。应用验证只依赖 Windows 系统库，普通构建以原子替换发布。[验收](knowledge/bootstrap-performance/runs/2026-11-23-n3-native-sdk.md)


2026-11-21 N4.4 验收通过。生成器可用 native-generator 模式直接启动上一代 EXE。代际固定点以 C++、完整 HUAB 和行为验证，PE 原始字节与时间戳归一结果独立记录。[实施记录](knowledge/bootstrap-performance/runs/2026-11-21-n4-full-entries.md)

2026-11-21 N4.2B／C 复用原生带类型容器与可写位置。Result 提前返回沿用固定 Clang 的语句表达式和错误来源链，字符串切片只复制选定片段。[验收](knowledge/bootstrap-performance/runs/2026-11-21-n4-lexer.md)

2026-11-20 N4.2A 按结构体字段类型依赖排列定义。顶层代码沿 C05 顺序执行，全局存储记录初始化状态，字段目标复用原生 RecordStorage 的保活机制。[验收](knowledge/bootstrap-performance/runs/2026-11-20-n4-records.md)

2026-11-20 N4 以验证后的 C05 Core 为第一版原生后端输入，保留 Hua 字节码编译器作为行为对照。N4.0／N4.1 已验，先按真实依赖扩后端，再完成原生编译器代际闭环。[N4 首阶段验收](knowledge/bootstrap-performance/runs/2026-11-20-n4-scalar.md)

2026-11-20 Windows N2.1–N2.5 按已验范围关闭。普通名义载荷需递归可快照，局部 async 自调用须通过调用或 spawn，真实 IOCP 取消以收到内核完成为资源退休点。下一阶段沿原有 N4／N3 和 C04 实测路线推进。[Windows N2 验收](knowledge/bootstrap-performance/runs/2026-11-20-n2-final.md)

2026-11-18 用户确认现阶段以 Hua 自身扩展语法、标准库和产物生成能力为主，逐步收缩 C++ 实现职责。Windows huaBin 已按可搬移 SDK 交付，仓库外样例、缺依赖和 C2/C3 验收通过。[证据](knowledge/bootstrap-performance/runs/2026-11-18-windows-seed-sdk.md)实现、测量与 N2/N3/N4 的次序见[总规划](../docs/设计决策与未决事项.md#hua-owned-toolchain)。标量 async/await 已通过旧种子重建及两代验收。P0 已完成源码标准模块接入与完整阶段归因。C04 是后续性能工作的首要热点。[验收](knowledge/bootstrap-performance/runs/2026-11-18-selfhost-scalar-async.md)

2026-11-18 用户批准 N2.1–N2.2。采用 Windows 纤程承载原生栈，等待和结果交付复用 VM TaskRuntime。首片使用一个固定计算线程和标量跨 Task 边界。N2.3 再扩展快照、清理与公开取消／超时，[当前范围](../docs/运行时与扩展设计.md#native-task-single-worker)。

2026-11-04用户明确确认下一批24接口按推荐实施；2026-11-05收尾。checked返回Result<int,string>，wrapping按64位补码，saturating钳制；pow指数非负、0**0=1，checked负指数为Err MATH_DOMAIN，其余为E4003；双曲函数沿用Result<float,string>及有限值。普通算术与除法规则保持。

2026-11-04用户选择标准库其余P1主线并确认首批6接口按推荐实施；64位补码，旋转次数0–63、越界E4003，Set按键存在。已完成本批功能验收，性能保留按运行记录；S2-2候选暂不展开。


## 2026-10-30 S2-1性能闸门决定

Entry尺寸下降未产生整体收益；两个接入候选撤回默认，保留实验与反例。S2-1未完成，不据此推进全局Value替换；后续S2-2先核定标量槽如何绕开通用Value处理，保持全部既定语义和超时即停规则。

## 2026-10-29 第二优先交接决定

用户要求记录并跨电脑交接[第二优先执行方案](../docs/VM与自举性能改造分析.md#execution-storage-priority2)，实施顺序固定为S2-1栈/位置池、S2-2类型槽、S2-3帧/逃逸环境、S2-4Value。保留第一优先语义成果，不承诺旧估算1.5–2倍，不以尺寸减少替代端到端收益。每切片独立验收、可回退；本轮仅文档，后续明确继续从S2-1起。

## 2026-10-30本轮接续

2026-10-30：当前 main@776d5f8 的 C07 正式自身闭环已验收。14模块/291088字节，210.844秒、1281255218步、peak_calls 52，C2 4195418字节、CRC32 3424058752；独立reader、编译器源码移除、生成行为和示例源码移走执行均通过。本轮未改生产源码/预算，未重跑C08或全量CTest，未提交推送。 保留现行1000亿步/600秒合同，不使用旧500M门槛重新阻断；C07结束不代表全部A11/C08/C09/G3或HUAB20接口覆盖完成。

详见[正式记录](knowledge/bootstrap-performance/runs/2026-10-30-c07-acceptance.md)。


更新2026-10-22。

## 不变合同

小核心/静态类型/显式转换、struct/interface/composition；注释#及嵌套#* *#，文档标记##与#** **#预留；/真除法、//向下整除、%与//一致的余数、**幂；数组尺寸0或[1-9][0-9]*，禁止[02]/[0_2]。E0、ER-DEC-01–08、RS-DEC-01–14及A07 8层/32轮/512重置、未知保守/别名/只读/写能力保持。Hua自举可依赖C++ VM/GC/OS原语，不能让C++前端代做声称由Hua完成的分析/生成。

## 2026-10-20以来的决定

- **compiler执行配置**（2026-10-20实现，用户随后要求接续该方案）：以600秒墙钟为主，步数上限1000亿只防死循环；128调用深度、GC间隔65536、16MiB报告不变；默认run配置100万步不变。
- **C04误报修复**：Hua C04与C++检查器（src/sema.cpp）规则不一致处按C++规则修正（Member保留record_copy、复制记录成员、list.snapshot元素类型、map循环绑定类型、空map元素形状）。
- **结构相等**（2026-10-22，用户授权F1）：`==`/`!=` 对struct、枚举、Map、Slice/数组、List、Result、Optional、Bytes按内容比较；函数、Task、File、Buffer、Json、Error仍E4008。规则见docs/语言设计与类型规则.md#structural-equality。C04比较函数改用`==`。
- **指令融合计步**（用户指定）：加载时融合仍按原指令条数计步；HUAB与步数不变。
- **GC**：分代时间表（7小+1全量）与回收计数由测试固定，只做机制优化；“无环对象不入环检测”会改变std.gc.collect()计数，须用户先定合同。
- **文档**：docs/VM与自举性能改造分析.md为第10份活文档（用户2026-10-22确认），记录性能步骤结论；完整逐轮过程仍在.codex-sync/knowledge。进度只在概览，任务/优先级只在设计决策。
- **性能验收方式**：每个子项用perf/ab_bench.py交替A/B（步数不变、输出与.expect一致），完整自举产物逐字节相同（改编译器源码时改为重做C2=C3），此前通过的72项CTest全过。单次计时受机器状态影响大，只比较同一时段的结果。
- **提交/推送**：仅在用户明确要求时；2026-10-22用户要求推送，已推送到origin/main。

- compiler配置600秒墙钟为主，步数上限1000亿
- ==对struct/枚举/Map/Slice/List/Result/Optional/Bytes结构相等，函数等仍E4008
- 加载时融合按原指令条数计步，HUAB与步数不变
- GC时间表与计数不变；无环对象不入环检测需先定计数合同
- docs/VM与自举性能改造分析.md为第10份活文档

- 2026-10-23 P4-S1：C04摘要第2轮起按被调用方优先访问，已在当前main上验收（同输入-18.7%步、产物不变、C2=C3）；文档按新结构更新（性能日志0.1/0.2/0.3、项目概览、开发指南、README、HUA-D037）。用户已接受stats.work一类内部计数差异。

- 2026-10-23 **用户决定调整优先级**：暂停自举（C线：C04/selfhost改造、C09/G3验收）任务，先做通用性能优化，目标是在 perf/reference 的同算法微基准上赶上CPython量级（每个基准 Hua/CPython ≤2倍，进一步争取≤1倍，以 `perf/reference_bench.py` 同机同时段实测为准）；达到后再补标准库。性能改动仍须保持语义、步数与HUAB不变，自举产物逐字节相同作为回归检查。

- 保留A与B，撤回D；激活环境shared_ptr/weak_ptr开销待寿命证明后单独设计

- 剩余逐指令开销来自协程帧、336字节Instruction与144字节Value，需P7/P6；P5收益约5–18%

- 未修改仓库代码与构建配置；方案待用户选择：A清单、B第三方分配器（暂不引入）、C从源头减少分配

- 暂停自举；标准库对齐为当前主线，VM性能作为约束与并行候选

- take_text每次验证UTF-8（跳过验证需改Buffer共享存储，未做）

- D5 transparent comparator reverted: long keys +8 percent but SSO keys -7 percent and unrelated core -4 to -6 percent; keep map_find wrapper only
- New module dispatch checks guarded by since>=10 first; unguarded string compares cost list/01 7 percent

- Routine per-thread frame pool reverted: no gain
- Callback frames point to bytecode span or own a copy; host span dangled during error unwinding

- No is_nan/is_inf (float always finite) and no math.pow (** covers)

- std.random dispatched early in invoke_standard with direct argument checks (generic checks made draws slower than a manual LCG)

- Observed about +-7 percent build-to-build layout variance on string benchmarks, non-monotonic, not attributed

- No new types: durations are int nanoseconds, time points are int Unix milliseconds

- async main body runs as a task, so os.exit there is E4104 under X3

- Replaced CopyFileExW with exclusive create plus streamed copy (CopyFileExW was slower than manual read/write)

- test/log按T1-T7推荐定稿（2026-10-24）

- alg提案按U1-U7推荐定稿（2026-10-24）

- partition多返回、zip_with带回调按较短截断、windows共享一份只读副本、dedup就地返回删除个数（用户2026-10-25定稿）

- 2026-10-29值复制使用私有表示优化，保持readonly/mut、defer、Task深快照、HUAB字符串种类4及Native ABI1；复杂外层/能力投影保守复制，不把减少申请字节当作整体提速。

- 以性能文档execution-storage-priority2为唯一详细方案；收益按交替A/B验证，超时即停，不自动全局16字节Value或完整自举。

- 不以Entry尺寸下降替代实际收益；生产VM保持原实现，候选源码归tests/experimental/s2-1，便携补丁和失败过程保留。

- 本次C07按现行1000亿步/600秒合同验收；旧500M失败只作历史。

- 用户2026-11-04已确认本批6接口推荐方案；旋转不按模64归约。

- 用户已确认6接口按推荐实施；HUAB21，旋转次数0–63、越界E4003。
- 功能验收通过；严格全项无退化保留07_strings源模式约6%差异及诊断。

- 用户确认24接口按推荐方案；since22，checked为Result、wrapping补码、saturating钳制。

- center奇数差额放右、codepoints与chars都提供、slice_runes越界Err、非法码点Err不替换、utf8_decode失败(-1,0)、HUAB23（用户2026-11-07定稿）

- 用户2026-11-07定稿六组提案全部按推荐，并要求每组提交推送；通用Reader/Writer仍后置

- 复用 ManagedHeap 回收递归类型与闭包可达对象。经证明稳定的局部字段可延迟定位。零长度递归 Slice 共享不可增长的空存储。

- N1 当前完成 Windows 自举与动态边界两项验收，其他平台暂缓。

- 两条路线在性能文档 0.3 节维护。其他平台验收暂缓。

- 用户确认现有实现作为百科基线。确认范围与执行器、平台、验证范围分别维护，未实现候选继续单独列明。

- 显式等待继续交付独立结果。复杂数据走既有复制与诊断。

- 保留完整 Hua 语义分析，按每个单元的生成实现和接口复用对象，维持显式初始化顺序和 600 秒预算。

- 按 Core 规模选择合并单元，标量运行时与完整运行时分别链接，便携 PCH 依赖按内容和 NTFS 快照核定。

- 复用 N3.5 发布驱动、缓存和现有 Windows 参数转义。

- 仅在测试夹具派生层适配 origin_pool 私有存储并保留实验分支 --source 兼容；生产编译器与运行时源码保持零修改。

- 无 hua.package.json 时保持原有单目录解析；存在时统一根包相对路径与外部包 @pkg/<name>/... 逻辑源码身份，std 保留、唯一解码 JSON 键、异目录冲突报 E5004，循环报 E5002。

- HUA-D036（宿主 sema 耗时超时）与 HUA-D037（3 项既有测试断言漂移及 archives_extensions 变异空操作）按用户要求列入后续待办。

- 第二批（hn::Str 24B SSO + strings 去桥接 + Map 异构查找）与第三批（VM 同构无装箱容器/PlainRecord 超指令 + Copy-and-Patch 基线 JIT）任务级方案已写入 VM与自举性能改造分析.md 0.3 节与 designs 文档，约定每完成一批后立即从活文档移除对应待办方案描述。
