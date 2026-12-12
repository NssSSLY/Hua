# 2026-12-12 · Task、标准库和 Windows SDK 审查实测

## 身份与范围

Windows x64，`master@85a74de` 加本机在途的模块组 4 源码及本轮修正。未拉取异机改动。原 SDK 和源码有 9 份同名编译器文件不同步。默认 `hua` 解析到项目 `huaBin/bin/hua.exe`。本机未找到 CMake、Ninja 和 CTest，用项目 LLVM MinGW、已有构建的对象和链接参数重编相关单元。下面均为本轮实测，未做干净的全量构建、全量 CTest 或 Linux 实机验收。

## 同输入与结果

- `tests/audit_regressions.py` 覆盖 9 组 AST、VM、移除源码的 HUAB。单、双 worker 传同一任务、别名、重复及逆序组合，副作用仅输出一次。真实失败保留 E4004，独立取消为 E4101。Python 普通和关键字调用各经历原函数、重新赋值，旧句柄及恢复后结果保持正确。CSV 覆盖非法参数写入前拒绝、UTF-8、恰好达限、超长、引号内换行、4096 字节跨块 CRLF。
- `tests/task_resume_tests.py` 18 例、129 项检查通过。`tests/step2_2_concurrency_tests.py` A/B/C 与信号等待通过。B 原夹具只估算窗口宽度。另在 16 MiB 文件中经慢消费者读取 3 个 32 KiB 窗口，实测位置 98304，下一字节 24。未据此声称进程峰值或吞吐改善。
- `python tests/tools/sync_stdlib_contract.py --check --self-test` 通过，6 个反例全部识别。源码标准模块由清单装配，按入口核对编译器导入及安装文件，Linux 映射补齐 `std.conc`。本机 SDK 核对 117 项主清单和 5043 项工具链清单，全部大小及 SHA-256 相符。旧版改动前主清单 110 项，另有相同 5043 项工具链。
- `python tests/step4_pkg_bind_tests.py --sdk huaBin` 在系统最小 PATH 验证内置 Clang、外部 CPython、包绑定、刷新、锁定、错误与无源码执行，含 6 个布局反例。`python tests/windows_sdk_stdlib_tests.py huaBin` 通过搬移、命名空间、签名与兼容诊断。SDK 随包提供桥，不捆绑 CPython 运行时。
- 仓库外 Pair 样例的检查、AST、VM 和两种自举归档器成功，种子与原生归档器生成的 HUAB 逐字节相同，输出 `16 8 9 123456789`。同源直接 `--release` 在第一行报 `E8001 unsupported native structure ... repr_c`，交 D047。另一个仅使用 Task、CSV 和窗口的程序可独立生成 EXE，与 HUAB 同样输出一次 `once`、`[7, 7]`、`16 24`、`abc`。安装版该次缓存未命中，生成 1 次 657 ms、编译 4 次 17658 ms、链接 1 次 549 ms，此数仅为单次功能验证。

## Windows 栈溢出与自举闭环

旧原生工具在生成自身时以 Windows 栈溢出退出。以宿主构建生成器 HUAB 用时 189.808 秒，VM 生成 15 个翻译单元 240.156 秒，计 859958753 步，峰值调用 71。用四个工作进程编译 259.91 秒。Clang 栈用量报告中 `types.expression_body` 为 249928 字节，`lowering.lowered` 为 160120 字节。仅调整 PE 链接栈为 64 MiB 后，46.934 秒仍栈溢出。

定位到 [native_rt.cpp](../../../../src/native_rt.cpp) 创建根纤程时另设 8 MiB，覆盖了链接选择。按 [CreateFiberEx 文档](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-createfiberex) 让根继承 EXE 的预留，子 Task 保持 8 MiB。复用相同生成代码对象并重链后 52.905 秒完成再次生成。`tests/sdk_fiber_stack_tests.cpp` 测得根 67107327 字节、子 8388127 字节可用。发布驱动在显式开关及两个编译器入口名匹配时启用 64 MiB，其他程序保持 8 MiB。逐次切换开关和文件名，实际 PE 预留为 8、64、64、8、8 MiB，末次命中原配置缓存。

- VM 与 G1 对 `selfhost/native_main.hua` 的 15 对 cpp/hpp 全相同。G2 复用相同模块对象后重链，G1 与 G2 文件 SHA-256 均为 `cfe66073e837ee33f092f6e452587e20cafc69d42942ec6d5e797c642bf287d0`。此处复用了对象，不代表两次独立冷构建。
- A2 生成 17 个单元 61.351 秒，复用 12 个并编译 5 个。原生 A2 以 `selfhost/archive_main.hua` 生成 C2 用时 61.957 秒。VM 运行 C2 并编译同一入口生成 C3 用时 263.302 秒。二者均为 HUAB 17，105834 条指令，7070076 字节，SHA-256 同为 `f2972a4c0f0c13973f94ebeadddacde84f0925623ea75b4c5bd63709934daf25`。600 秒限制分别用于各次编译，未把准备及装配合计为一次自举。
- 两次宿主 C1 在不同目录生成，原始文件散列不同。分别核对头部长度与 CRC，剔除源码表中安装目录前缀后 27 条记录逐项一致，之后 5624067 字节完全一致。最终装入最新宿主生成的 6166230 字节 C1。路径无关可复现性仍待 D039。D036 持续跟踪大栈帧和越界前诊断。

日志与原文件备份位于本机 `tests/artifacts/audit-20261212/`，不作为可分发依赖。[下一项](../../../../docs/设计决策与未决事项.md#review-priority)
