# 2026-12-12 · Windows x64 资源移交与函数值

## 编译与修正

- 本机没有可用的 CMake/Ninja 命令。用 LLVM MinGW 重编相关对象、重建静态库并链接宿主。新宿主生成最终 compiler.huab 用时 249.922 秒，期间有并行构建，不能和性能基线横比。
- 初次自举把 fn 当用户泛型，修正归类。局部闭包别名用于 spawn 时，改用已有被调方事实解析，局部 fn 身份通过 runtime_name 统一作用域分隔符。旧 SDK 与新宿主均允许没有引用文件的闭包克隆，修正旧测试并保留真正捕获的反例。
- 两次串行发布工具构建在旧源码失效后主动中止，分别运行 531.5、327.46 秒。新源码重新生成 17 和 15 个单元，用时 62.98、83.61 秒。比对生成源码和所含本地头文件，只编译 10 个不同或缺失的单元，其余复用本轮 SDK 相同工具链、编译选项及头文件生成的对象。链接工具使用 64 MiB 预留。没有把中止构建计为通过，没有重复跑完整自举性能基准。
- 校验安装前后 117 个文件的大小和 SHA-256，更新种子 CRC、宿主指纹、静态库、编译器源码、归档器、生成器和格式化程序。原文件备份在 tests/artifacts/p0-1212/before。

## 本轮实测

- `python tests/p0_ownership_function_tests.py huaBin/bin/hua.exe tests/build --compiler huaBin/lib/bootstrap/compiler.huab --compiler huaBin/lib/compiler/hua-archive.exe --generator huaBin/lib/compiler/hua-generator.exe` 通过 32 组、179 次宿主命令断言，另有两个 Hua 编译入口和生成器拒绝检查。覆盖文件、TCP 本机环回、借用、失败、取消、二次移交、GC 保活、快照与签名负例。
- 文件 36 例 194 检查，批量文件 46、标准库回调 57、单工作线程任务恢复 18 例 129 检查。底层资源 25 例 5709 检查、文件资源 17 例 320 检查、恢复调度 7 例 458 检查。TCP socket、任务并发上限与收尾通过。
- 标准库合同和 6 项负例、2.2 并发及语法、审查回归含 Python 桥、Windows SDK 标准模块搬移和本机流/HTTP/HTTPS/取消在 VM 与 HUAB 通过。普通原生 EXE 输出 42，新语法原生发布 E8001 且无 EXE。
- 本次没有重测 Linux、完整 CTest 和 C2/C3 代际一致性。单向移交还未提供池化归还或通用外部句柄支持。
