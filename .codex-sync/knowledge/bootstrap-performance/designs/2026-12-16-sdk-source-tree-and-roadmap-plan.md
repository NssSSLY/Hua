# 2026-12-16 Hua SDK 源码树收敛与现行待办整合方案

- **状态**：已确认规划（纯文档落盘，未迁移目录，未修改源码）
- **基线**：`master@1d70ecd`（含本地 12-13/12-14 未提交工作树；异机 `2.3 / 3.1 / 3.2` 待合流）
- **权威总表**：[docs/设计决策与未决事项.md](../../../../docs/设计决策与未决事项.md#selfhost-coverage)

## 1. 背景与核心目标

对比本机 Go SDK（`go1.27.1`，235.47 MiB）与当前 `huaBin/`（455.93 MiB，其中 LLVM-MinGW 占 311.14 MiB / 68.2%）并完成独立目录实测后，确认三项结构痛点：
1. `selfhost/`、`std/` 与 `huaBin/src/` 存在重复维护风险；
2. 未设置 `HUA_HOME` 时导入纯 Hua 标准库报 `E5001`（缺少可执行文件相对路径自动推断），且新增纯 Hua 标准库仍需重编 C++ 宿主（`generated_sdk_modules.inc`）；
3. 缺少 SDK 自身重建、校验、安装回退入口，以及可选原生工具链的组件拆分。

**用户确认原则**：
- 构建产物不放进源码树；
- Hua 自身的编译器、纯 Hua 标准库、CLI 工具、API 合同与文档逐步收敛为唯一源码树；
- 过渡期 C++ 依赖保留在明确边界内，按阶段 1→3 逐步迁移为纯 Hua；
- **不压缩现有任何标准库待办任务（`HUA-D044`、`D012`、`D022` 等）的优先级**，将 SDK 能力融合进既定 `D024-D` / `D038` / `D039` 路线。

## 2. 目标目录边界与三组件拆分（合流稳定后执行）

```text
hua/                            # 唯一 Hua 源码树（不含构建产物）
├── src/
│   ├── compiler/               # 自举编译器（现 selfhost/）
│   ├── std/                    # 纯 Hua 标准库（现 std/，逐步吸收 C++ 纯逻辑标准库）
│   └── cmd/                    # 纯 Hua CLI / fmt / test / pkg / doc / sdk 工具
├── api/                        # stdlib_manifest.json、HUAB/ABI 兼容合同
├── doc/                        # 语言规范、Hua参考手册.html
├── host/                       # 过渡期 C++ 底座（现 src/ + include/，随阶段 1→3 收缩退役）
├── packages/                   # 外部桥接扩展（python / sqlite 等）
└── tests/                      # 回归与六路径测试
```

- **构建与安装输出目录**（如 `huaBin/` 或 `C:\file\hua`）：仅存放编译产物（`bin/hua.exe`、静态库、自举种子、可选工具链），不作为手工编辑源码目录。
- **用户目录隔离**（如 `%USERPROFILE%\hua\`）：存放 `HUA_PATH`（第三方包/用户工具）与 `HUA_CACHE`（构建缓存），保持 SDK 只读干净。
- **三组件按需发行**（可装入同一 `HUA_HOME`）：
  1. **Hua Runtime**：VM、运行时及必要依赖（部署运行 HUAB）；
  2. **Hua SDK**：编译器、标准库源码、CLI 工具、API 清单与离线文档（日常开发与自举）；
  3. **Hua Native Tools**：可选 LLVM-MinGW / 链接器 / 原生运行库（`hua build --release` 独立 EXE）。

## 3. 与现行待办融合的三步推进顺序

| 阶段 | 对应编号 | 核心任务与验收条件 |
|---|---|---|
| **条件置顶** | P0 `D038/D039` | 异机 `2.3 / 3.1 / 3.2` 到达后优先合流，核对 HUAB 39、清单、错误与流合同并重建 SDK |
| **第 1 步（合流前可立即做，不搬目录）** | P1 `D024-D` | 迁 `help`/`version`/`env`/`doctor` → `fmt`/`check`/`build`/`run`/`test`/`pkg`/`release`；补 `HUA_HOME` 可执行文件相对路径自动推断（消除 `E5001`）与 `doc/Hua参考手册.html` 随 SDK 装配 |
| **第 2 步（不降标准库优先级）** | P1 `D038/D044` | 前置改由运行时读取 SDK 内 `stdlib_manifest.json` 发现纯 Hua 标准模块（替代编译期 `generated_sdk_modules.inc`，保留 `since` 门禁且免重编 C++ 宿主）；随即推进纯逻辑标准库迁入 `std/*.hua` 与 3.3/3.4 标准库任务（`D022`） |
| **第 3 步（合流稳定后执行）** | P1 `D039/D034` | 收敛唯一 Hua 源码树与构建产物解耦；落地 `hua sdk rebuild / verify / install` 自建与回退命令；拆分 Runtime / SDK / 可选 Native Tools 三组件与 `HUA_CACHE`/`HUA_PATH` 隔离；完成 `C09`/`A12`/`B10`/`G1–G3` 总体验收 |
| **远期阶段 2 / 3** | P2 `D009/D010`<br>P3 `D014/D029` | 阶段 2 直接机器码后端去 Clang/LLD；阶段 3 受控内部方言重写 VM / GC / Task 调度 |
