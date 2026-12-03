# Hua 跨模块实现审查

2026-12-04。基于本地 main@0e354e6 加未提交的步骤 1.3 工作树。审查覆盖宿主与自举类型规则、VM／原生入口、归档能力声明、包解析、C 嵌入、调试、性能观测、CSV 和 SDK 门禁。下列证据来自源码和一项 Windows 候选 SDK 功能对照，属于按风险抽查。完整套件、竞态检测和 Linux 均未执行。优先级是修复建议。

| 优先级 | 发现与影响 | 修复方向与放行条件 |
|---|---|---|
| 高 | 宿主 C++ 原生生成器的 task_payload 未接入 Zone/Layout，自举规则已接入。Windows 候选 SDK 对同一正常样例，时间类型经 async 返回后，run 输出 0、退出 0；native -o 返回 2 并报告 unsupported native Task result type Task<std.time.Zone>。上轮 release 使用独立的自举生成器。 | 对齐原生参数与返回值快照的准入及表示；对 Zone 和 Layout 各测异步参数、返回与聚合，分别覆盖两套生成器。定位 src/native.cpp:276、348、1452；selfhost/type_rules.hua:134；tests/time_step1_3_tests.py。 |
| 高 | 包锁收集按名称提前复用，递归时未传依赖声明中的期望名；正常模块加载器会核对名字和规范目录。锁定与检查复用同一宽松逻辑，可对编译器会拒绝的依赖图报告成功。 | 抽取或共享清单与身份验证规则。同一目录的合法菱形只锁一次，同名异目录和声明名不符在 lock/check/编译三入口一致拒绝。定位 src/pkg_lock.cpp:204、238、309；src/module.cpp:230、242；selfhost/modules.hua:486、505。 |
| 高 | DAP 协议循环与被调试程序输入使用同一个 stdin；事件和响应在写锁外递增同一个普通序号。交互输入可能干扰协议；两个线程并发发送时存在数据竞争。 | 给目标程序独立输入源；把序号分配与完整帧写入放进同一个临界区。验收输入互不消费、序号按实际发送顺序唯一递增。定位 src/dap.cpp:192、206、212、221、281。 |
| 高 | DAP 在目标线程只捕获 Diagnostic/std::exception，正常 os.exit 使用独立类型 ProgramExit；C 嵌入入口会把同类型退出归为 unknown VM runtime error。DAP 对 main 返回 Err 也只保留退出码，丢掉已有错误报告。 | 按各入口合同接收显式退出并保留目标退出码；共用入口失败格式化，把 DAP stderr 作为输出事件发送。以正常退出、显式退出、main Err、诊断四类分别验证 CLI、DAP、C API。定位 src/system_stdlib.cpp:179、include/hua/value.hpp:86、src/dap.cpp:289、src/embed.cpp:123、src/entry.cpp:27。 |
| 高 | CSV 忽略多处 list.append(fields, ...) 的 Result；到达 List 字段数上限后仍可沿成功路径返回已收集的字段。行长检查按整个预读缓冲计数，也会将下一条记录的字节计入当前记录。 | 写入失败显式适配 csv.limit，按当前记录消费量计上限。用字段容量和字节上限相邻的合法/超限输入验证，合法记录在不同分块下应得到相同结果。定位 std/csv.hua:53、89、127、173；src/binary_stdlib.cpp:118。 |
| 中 | CSV 在引号内外的逐字节循环中反复调用 buffer.bytes(pending)，该操作每次复制整块。单条长记录的累计复制量可呈二次增长。 | 缓存不可变输入块和游标，按字段片段写入，按消费前缀回收。用不同长度的同类记录观察总复制量和峰值内存，性能倍数待测。定位 std/csv.hua:103、164；src/binary_stdlib.cpp:9、127。 |
| 中 | pkg lock 直接截断原锁文件写入，并在流关闭前报告成功。写入失败可能破坏原锁，关闭时才出现的错误不参与返回值判断。 | 在同目录写临时文件，检查写入和关闭成功后原子替换。补验成功更新、失败保旧与并发读完整性。定位 src/pkg_lock.cpp:278。 |
| 中 | DAP 对正行号直接回 verified，但只在函数进入时按声明行比对。函数体内部断点可能显示已验证却永远停不住。现有测试只在函数声明行设断点。 | 支持范围内完成可执行位置绑定；无法绑定时返回未验证及原因。语句级断点需单独接入指令位置。定位 src/dap.cpp:243、322；tests/p3_profile_debug_tests.py:89。 |
| 中 | --profile-cpu 使用 steady_clock 测经过时间，等待会计入；打开观察器也会绕开方法 JIT 和原生循环。热点数据可能代表另一条执行路径。 | 报告时钟种类和实际后端路径，分别展示普通运行与观测运行；需要 CPU 时间时采用适当计时方式。现有调用次数测试不能验证时间含义。定位 include/hua/profiler.hpp:34、97；src/register_vm.cpp:1987、2084。 |
| 中 | stdlib_contract 的 SDK 分支仅在找到 manifest 时检查，且只核对六个编译器文件与源码模块路径映射。type_rules.hua 和已安装 std/*.hua 内容不在该段逐字节对照内。 | 区分仅源码模式与明确要求 SDK 的模式。后者缺清单应失败，按清单核对实际模块文件，并覆盖类型规则、宿主/自举导入和已发布工件身份。定位 tests/tools/sync_stdlib_contract.py:545、565；scripts/package-windows-sdk.py:203。 |

已有 HUA-D036 的宿主前端耗时和 HUA-D037 的断言漂移未在本轮重跑，不计为新故障。1.4/1.5 的接口尚未冻结，其设计问题另见提案。建议先修宿主生成器和三条入口的正确性问题，再处理 CSV、调试器与观测/发布门禁。
