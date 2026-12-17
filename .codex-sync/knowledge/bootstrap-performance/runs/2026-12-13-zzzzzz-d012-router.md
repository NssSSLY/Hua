# D012 / 3.3 · Windows 路由验收

2026-12-13，`master@1d70ecd` 加本地工作树改动。报告位于 `tests/artifacts/d012-router`。本轮构建和测试有并行负载，耗时只用于复现。

- 增加 `std/router.hua` 及注册表。静态路径直接查表，动态按段数分组，按第一个不同段的静态优先级选择路径后再判断方法。编译时拒绝等形重复，预生成 Allow。全局中间件逆序组合，支持前后处理及短路。
- 初测见 alg.sorted 返回 Result、可重绑定闭包需要显式签名，已处理。loop.json 记录宿主可传共享接入端、自举报 E8201。仅为 Task 只读参数递归识别 tcp.Acceptor。selfhost_async_tests.py 增加共享端切片正例和四个拒绝用例，15 正 21 反通过。
- 宿主用原 SDK 配套 Clang 重编 module.cpp 和 lsp.cpp 导入表，更新语义库并重链。按上轮参数构建 archive_main.hua 种子和分模块发布工具。G2/G3 的 30 份源码和头文件、A2/A3 的 34 份源码和头文件分别相同。生成器 EXE SHA-256 `5f81aa2f15c4b8ddaed6c0971a854f2eaa6781bad6c91ce0126e79922afb0b70`，归档器 EXE `1fd992d8154a9955fee0e2b718b76be61c04c7bc4a5865575ebbbf60f1828d50`，各自两代相同。
- 原生归档器生成 C2 用 69.0 秒，VM 运行 C2 以 compiler 预算生成 C3 用 270.391 秒，969790991 步，峰值调用 71。两份均通过 check，7571259 字节，SHA-256 `8ead2209bcb87ba801af023d41c1996f2f13d0af2896973bab029d3799e863b6`。
- `python tests/language_coverage.py --strict D12_HTTP D12_PATHS D12_LAYERS D12_EXAMPLE` 在暂存 SDK 和随仓 huaBin 分别通过 24 项。另复测 F25、B1_TASK、C_CANCEL、D16_EXAMPLE、D16_FILE、D16_SHAPE、D16_FNCHAIN、C_PRIVATE、N13 共 54 项。另将 tests/fixtures/p2-http-concurrency.hua 经同一 verify_case 跑六路径，慢请求、快请求、读取超时和监听关闭均通过。报告 router.json、installed.json、nearby.json、concurrent.json。
- SDK 清单 SHA-256 `a06dce2be5dad4c71b8ad33c715c091ae195c165625f9a90733eb3da4e1c7781`，清单 121 项、种子 CRC、标准库合同与 6 个反例通过。只核对 Linux 清单，未实测 Linux/macOS。异机网络模块合流后重验。
