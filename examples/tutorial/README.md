# Hua 语言新手全功能教学示例（`examples/tutorial`）

本目录是一套按章节拆分的完整 Hua 教学项目，涵盖语言核心语法、类型与抽象、常用标准库以及截至 **2.1 阶段**的并发 `Task`、SIMD 与系统信号（`std.signal`）。所有章节均通过总入口 `main.hua` 串联运行。

## 目录结构

```text
examples/tutorial/
├── README.md                          # 本说明文档
├── main.hua                           # 总入口：按顺序串联运行全部 8 章
├── ch01_basics/package.hua            # 第 1 章：注释、const/let/var、定宽类型、算术/位/逻辑运算符
├── ch02_control_flow/package.hua      # 第 2 章：if/else、while、for 范围与步长、break/continue、短路、多赋值
├── ch03_functions_errors/package.hua  # 第 3 章：多返回值、mut 借用、闭包、defer、Optional(T?)、Result 与 ?、std.error/std.result
├── ch04_types_abstraction/package.hua # 第 4 章：struct、方法、interface、带载荷 enum + match 守卫、显式泛型、数组切片与 clone
├── ch05_strings_text/package.hua      # 第 5 章：std.strings、std.regex（PikeVM 命名捕获与替换）、std.encoding、std.url
├── ch06_data_structures/package.hua   # 第 6 章：std.list、std.maps、std.sets、std.deque、std.heap、std.bytes/buffer、std.alg、std.math/random
├── ch07_io_formats_system/package.hua # 第 7 章：std.path、std.fs、std.file、std.compress、std.crypto、std.json、std.time（含 IANA 时区/Layout）、std.os/log/gc
└── ch08_concurrency_signal/package.hua# 第 8 章：async/await、spawn、taskgroup、std.task、parallel simd、std.signal（优雅退出）
```

## 运行方式

在仓库根目录执行：

```powershell
# 静态类型检查
.\tests\build\hua.exe check examples\tutorial\main.hua

# VM 字节码模式运行（推荐）
.\tests\build\hua.exe run examples\tutorial\main.hua

# AST 解释器模式运行
.\tests\build\hua.exe interpret examples\tutorial\main.hua
```

> 若已配置 `huaBin/bin/hua.exe` 到 `PATH`，也可直接执行 `hua run examples/tutorial/main.hua`。
