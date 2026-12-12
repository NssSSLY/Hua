# 2026-12-12 · D044/D006 与 Windows SDK

## 本轮实测

- 三个源码模块分别增加 10、5、5 项，合计 10 个纯 Hua 模块、82 项。内建保持 35 模块 486 项及 41 个全局内建。宿主模块加载和 LSP 使用生成的名单，自举从 catalog.source_path 取路径。同步 Linux 安装清单，尚未实机复验。
- 泛型 List<T>{} 在自举实例化中仍有分类限制，库内采用已有的空切片加 list.from_slice。跨模块模板曾无法识别调用方 Row 与 e.Value，已在 Hua 泛型特化和名称解析中保留类型身份，校验导出属性。两个同名 Row 及私有 Hidden 的正反例通过。
- 重建后最终宿主种子 132.65 秒，格式化工具 6.24 秒。归档器与原生生成器重新生成 17、15 个单元，用时 43.53、43.48 秒。比对本轮生成源码与所含本地头文件，复用相同单元，只重编 generics、modules 与两个入口并完成链接。编译并行，数字不用于跨版本性能对比。
- 安装前 117 项、安装后 120 项文件摘要核对通过。合同同步检查和 6 项反例通过。P1 共 11 组，含一个非公开类型拒绝。其余 10 组分别执行 AST、VM，移开源码并设置不可用的 HUA_HOME 后运行宿主、自举种子、原生归档器各自产生的 30 份 HUAB。真实文件读取两条非空记录后还保留下一行。分批末尾没有重复读取。回调顺序、失败短路与错误上下文一致。
- 大输入夹具设逻辑上限一亿项，访问下标超过 10000 就报错。预编译 HUAB 在 compiler 执行预算下得到 [0, 5000, 10000]。Windows Job 对每个进程限制 128 MiB，Python 启动器和 Hua 所在 Job 报告单进程最高提交量 7528448 字节、组峰值 12931072 字节。只观察实际读取的 10001 项，不代表全量一亿项吞吐或常驻内存。
- P0 32 组 179 次宿主断言、2.2 语法、Windows SDK 标准模块搬移、审查回归、旧方法/接口/泛型四路径及 6 个错误诊断通过。三库组合示例经两个 Hua 编译器生成的 HUAB 长度 43502 字节、447 条指令、CRC32 3734522615。含回调的 iter、group、result 示例直接原生发布 E8001，无 EXE。
- 本机 tests/artifacts/p1-hua-1212/before 保留更新前文件，日志同目录。未测完整 CTest、Linux 和新代际固定点。

## 安装版复验

```powershell
$env:HUA_HOME = (Resolve-Path .\huaBin).Path
.\huaBin\bin\hua.exe run examples/iter_group_result.hua
python tests/stdlib_p1_tests.py huaBin/bin/hua.exe huaBin --compiler huaBin/lib/bootstrap/compiler.huab --compiler huaBin/lib/compiler/hua-archive.exe
python tests/tools/sync_stdlib_contract.py --check --self-test
```
