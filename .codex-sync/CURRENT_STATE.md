# 当前快照

2026-12-18 · master 合并 a7b3829 与远程 324cc5c。远程预览分派保留在 `selfhost/cli_preview.hua`。打开 CMake 的 `HUA_BUILD_CLI_PREVIEW` 可构建独立对照和预览程序，覆盖 fmt、check、build 和 build --release。随仓 SDK 继续使用本机正式入口。普通 build 尚需修复绑定包中 `List<NativeHandle>{}` 的 C05 降级，临时可设 `HUA_BUILD_BACKEND=host`。

Windows 本机合并前普通 build 对照 193 例，C2 与 C3 各 7,730,389 字节且一致。包绑定复现见 tests/artifacts/d024-build/bind，保留至修复。其余临时 SDK 副本待下一项核对清理，保留 rollback。合并后未复验 Linux 和完整 CTest。

[下一项](TODO.md)
