# 2026-12-18 · main 合并检查

父版本 ed732a1、768e284。Windows 合并源码登记 36 个内建模块、496 个函数、15 个纯 Hua 模块。重新生成宿主与自举合同和 Linux SDK 映射。两侧 39 接口保留原 since，I/O 使用 40。随仓 SDK 整体采用 master，main 的旧 SDK 可由 ed732a1 恢复。

Windows tests/build 重建 hua、hua_task_tests 和 hua_tcp_socket_tests。CTest 7/8，tcp_socket、p2_network、register_vm、task_runtime、signal_step2_1、net_step2_3、stage1_io_json 通过。stdlib_contract 报随仓 SDK 的 7 个编译器文件差异和 ip、bufio、fsx、jsonx 缺失。源码合同 --skip-sdk --self-test 通过，反例 6/6。

初次 2.2 试跑受 HUA_HOME 清单路径影响。进程内明确指定仓库 huaBin 和 HUA_BUILD_BACKEND=host 后批处理、背压、失败清理三路径通过，失败清理分别 48/61/32 ms。examples/router.hua 的 VM 和宿主 HUAB 均返回 200 与 Hello, Hua。尚待统一发行、旧版交叉兼容、完整 CTest、Linux 与自举复验。[计划](../TODO.md)
