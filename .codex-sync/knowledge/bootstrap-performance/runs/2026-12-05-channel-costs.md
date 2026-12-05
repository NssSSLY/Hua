# 2.2 通道性能归因与改造依据

> 已废弃（2026-12-05）。以下为撤回前的历史记录。当前实施入口见[重新规划](../../../../docs/标准库设计与实现路线.md#concurrency-replan)。

2026-12-05，Windows x86-64。本地 2.2 SDK，Hua 工作树基线 cd2fada 含既有未提交改动。分析对象是每条整数消息一次发送、一次接收。原生使用 Hua 生成器与随 SDK 发布的 Clang 23.1.2，Go 使用 go1.27.1。未测试 Linux、复合值、P99、峰值内存或整机自举。

## 发布构建计时

每种场景 20,000 条整数，校验和均为 199990000。建通道、取端点、关闭、打印、进程启动和编译在计时外。跨 Task 场景包含生产者启动和收尾。Hua 一个计算 worker 加根线程，Go GOMAXPROCS=2。每轮为每种实现启动一个进程，三种实现的次序随机，各进程内按下表场景顺序运行。舍弃第一轮，保留七轮。单位毫秒，中位数及最小至最大值。Go 为裸通道对照，未加 Hua 的执行级预算和取消合同。

| 工作负载 | Hua VM，HUAB compiler profile | Hua 原生 EXE | Go |
|---|---:|---:|---:|
| 同线程，交替收发，容量 64 | 52.656（51.560–131.332） | 40.714（37.386–69.346） | 1.004（0.520–1.240） |
| 跨任务，容量 0 | 78.386（69.484–263.486） | 52.455（47.181–116.230） | 6.191（5.519–14.636） |
| 跨任务，容量 64 | 55.245（50.021–94.944） | 27.021（25.442–39.780） | 1.571（1.012–1.717） |
| 跨任务，容量 4096 | 49.998（42.906–85.602） | 32.059（26.231–44.736） | 1.056（0.560–1.599） |

算术循环对照允许优化器化简，未用来相减。上轮容量 64 的原生/Go 比为 17.5，本轮为 17.2。两轮绝对数波动明显，不做跨轮提速归因。并行可以重叠生产消费，不能将并发用时减去串行用时来估算唤醒成本。

## 分配点与实际等待

以自举生成的原生 C++ 重链接诊断版本，覆盖普通 C++ operator new，统计 receiver 取得后至 close 入口的请求，涵盖测量及打印等小量外围工作。诊断版不参与发布版耗时排序。三轮同线程都观测到 20,000 send、20,000 recv、0 次登记为 parked、340,021 次普通 new、207,749,824 字节累计申请。单独仅运行同线程样例，按分配返回地址与大小统计并用 llvm-addr2line 符号化，得 340,026 次、210,310,264 字节。累计申请量包括分配器反复复用的空间，不能用于估算 RSS。按调用点尺寸取自该 Windows 构建。

| 主要分配点 | 单次字节 | 次数 | 合计字节 |
|---|---:|---:|---:|
| invoke_resumable 协程帧 | 3200 | 40000 | 128000000 |
| channel_operation 协程帧 | 1328 | 40000 | 53120000 |
| Waiter 及 shared_ptr 控制块 | 184 | 40000 | 7360000 |
| 参数 Value 存储，两种长度 | 288 / 192 | 各 20000 | 9600000 |
| ResultValue 及其控制块 | 112 | 40000 | 4480000 |
| 接收结果的 Value 及其控制块 | 112 | 20000 | 2240000 |
| 等待链表节点 | 32 | 40000 | 1280000 |

两个帧的累计请求占单场景捕获字节约 86.1%。这个比例只对应申请字节，墙钟各项占比仍未知。原生在两次 send/recv 调用之间通过 NativeFiber::wait 和 NativeFiber::run 进出控制器，即使队列立即可用也发生切换。VM 有独立调用分派，两条路径复用 channel_operation，尚未对 VM 做同一分配点统计。

三轮并发诊断中，容量 0 每轮恰有 20,000 次操作登记为 parked。容量 64 合计为 1,570、3,739、2,242，容量 4096 为 318、23、996（每轮共 40,000 个操作）。计数发生在通道锁内的等待登记点，登记后可能马上获配，不能等同于 OS 上下文切换。容量增大后仍有大量立即路径固定成本。

## 独立原生 A/B

相同 Hua 源码和生成 C++、同一工具链与静态库。A/B 都以 -O2 重编相同的原生桥和通道翻译单元，区别是 B 在通用原生桥入口先尝试 int、无限等待、双等待队列均空、缓冲可立即提交的操作。B 保留执行级配额、状态检查和普通 Result，将标量接收经 result_box 构造后才出队。命中时绕过两层帧、fiber 往返、Waiter、链表和通用载荷冻结。未命中才走旧路径。B 在容量 0 的访问还会多做一次锁内探测。该原型在临时目录运行，未作产品集成和完整语义验证。两版交替执行，舍弃首轮，保留八轮，中位毫秒。

| 场景 | A | B | 结果 |
|---|---:|---:|---:|
| 同线程立即 | 38.054 | 14.948 | 2.55 倍 |
| 跨任务，容量 64 | 28.279 | 18.323 | 1.54 倍 |
| 跨任务，容量 4096 | 28.573 | 17.852 | 1.60 倍 |
| 跨任务，容量 0 | 50.446 | 55.100 | 慢 9.2% |

联合改动只证明这一组开销值得消除。剩余成本仍含参数装箱、动态 Result、配额同步和消息表示。它们各自的时间比例、零容量退化的独立原因均需进一步对照。正式实现将匹配对端、入队、出队、等待登记放入同一套状态转换，避免额外探测后再从头执行。

## 实施与验收

1. 在分派到通用可挂起函数之前建立共享的同步尝试入口。在一次持锁判定中处理已有等待者优先、直接配对、有界队列和需等待状态；仅最后一种建立延续。须处理判定与注册之间的竞态，同锁注册或再次校验并完成交付。观察者在锁外通知。容量 0 优先匹配对端。VM/HUAB、两套原生生成器和 AST 共享队列语义。先证明立即路径中两种帧和等待节点为零，零容量无实质退化。
2. 原生为已知标量发出带类型的直接调用，VM 在已解析的内建调用点读写现有值槽。成功 Result 在内部用标记和就地值表达，需逃逸时才构造完整值，保留结构化错误、源位置和执行预算。标量有界缓冲按容量分段或按需使用环形槽，避免大容量空通道的预留内存失控。把无界和复合消息留给通用通道，扩展前单独测量。
3. 分别测量配额锁等待、直接唤醒、取消延迟、尾延迟及退回慢路径的次数。若执行级预算锁确有争用，再实现保持精确上限的合并记账；等待中的消息继续占额，失败或取消只归还一次。测多通道同时抢占预算。低优先级是不可变 Bytes/string 和复合值，须保留发送者退出后存活与可变后代隔离。
4. 同时保留裸 Go 与等背压、取消、清理、配额对照，结果分别报告。发布构建无插桩交错 A/B，记录耗时、分位数、分配/消息、申请字节、峰值、实际等待与唤醒。覆盖容量 0/1/64/4096、多生产消费、慢消费者与服务停机。正式验收仍是既定同项耗时比 ≤1.20 及 Windows 多路径合同，Linux 单独实测。门槛未达时按剩余分配点和时间剖析排序。

<details><summary>本次计时输入</summary>

Hua 环境 HUA_TASK_WORKERS=1，使用 hua build 生成 HUAB 后通过 hua run main.huab --execution-profile compiler 运行，原生使用 hua build --release main.hua -o native.exe。

```hua
import std.channel as ch
import std.time as time
fn producer(s ch.Sender<int>, count int) {
    for i in 0..count { unwrap(ch.send(s, i, -1)) }
}
fn measure(mode int, count int, cap int) {
    let c = unwrap(ch.make<int>(cap))
    let s = ch.sender(c)
    let r = ch.receiver(c)
    var sum = 0
    let start = time.monotonic_ns()
    if mode == 0 {
        for i in 0..count { sum += i }
    } else if mode == 1 {
        for i in 0..count { unwrap(ch.send(s, i, -1))
            sum += unwrap(ch.recv(r, -1)) }
    } else {
        taskgroup {
            let p = spawn producer(s, count)
            for i in 0..count { sum += unwrap(ch.recv(r, -1)) }
        }
    }
    let elapsed = time.monotonic_ns() - start
    print(mode, cap, sum, elapsed)
    unwrap(ch.close(c))
}
fn main() {
    measure(0, 20000, 64)
    measure(1, 20000, 64)
    measure(2, 20000, 0)
    measure(2, 20000, 64)
    measure(2, 20000, 4096)
}
```

Go 环境 GOMAXPROCS=2，使用 go build -o go.exe main.go。

```go
package main
import ("fmt";"time")
func measure(mode,n,cap int) {
    c:=make(chan int,cap); sum:=0; start:=time.Now()
    switch mode { case 0: for i:=0;i<n;i++{sum+=i}
    case 1: for i:=0;i<n;i++{c<-i;sum+=<-c}
    case 2: done:=make(chan struct{}); go func(){for i:=0;i<n;i++{c<-i};close(done)}();for i:=0;i<n;i++{sum+=<-c};<-done
    }; elapsed:=time.Since(start);fmt.Println(mode,cap,sum,elapsed.Nanoseconds());close(c)
}
func main(){measure(0,20000,64);measure(1,20000,64);measure(2,20000,0);measure(2,20000,64);measure(2,20000,4096)}

```

</details>
