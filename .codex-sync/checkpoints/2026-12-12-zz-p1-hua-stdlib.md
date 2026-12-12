# 2026-12-12 · P1 纯 Hua 标准库

工作树 master@85a74de，已保留前轮未提交改动。没有执行提交或推送。异机 2.3、3.1、3.2 尚未合流。

- D044/D006 已落地 20 个纯 Hua 接口，见 [API](../../docs/标准库与内建接口.md#p1-hua) 和 [样例](../../examples/iter_group_result.hua)。自举的泛型跨模块类型查找已按调用方实际身份修正。
- SDK 已更新，11 组 P1 样本与 30 份无源码产物核验通过。[本机证据](../knowledge/bootstrap-performance/runs/2026-12-12-zz-p1-hua-stdlib.md)
- 当前限制为依赖函数值的直接原生发布 E8001，未进行 Linux 实机、全量 CTest 及 C2/C3 固定点验收。迭代错误使用 string，自定义 pull 源要推进游标，nil 表示结束。
- 下一项 P1 D046，从 Hua 原生生成器接入普通函数值和闭包生命周期。若异机提交可用先做 P0 D038/D039。详见 [TODO](../TODO.md)。
