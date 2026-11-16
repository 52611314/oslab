# Lab4 进程上下文切换与调度策略设计笔记

学号 2024302181049，个人策略 LAB4_POLICY_ID=9。按 V3 说明书和 v2 增量包实现单核验收；Lab3 基线提交 7bd120e，远程 master 与 lab3-submit 已推送，本地 lab4-start 指向同一提交。Lab4 的源码、测试会话与本设计笔记一同提交保存。

## 起点与本次改造

| 项目 | 原 Lab3 | Lab4 |
| --- | --- | --- |
| 进程保护 | 单核系统调用期间关中断，无自旋锁模块 | 每进程 lock，父子关系 wait_lock，输入和 ticks 各自条件锁 |
| 调度现场 | 静态 current 与 schedctx | cpus[0] 内 context、proc、noff、intena |
| 首次切入 | context.ra 直接到 usertrapret | forkret 先交还 p->lock，再 usertrapret |
| 让出 | 用户时钟已接入简单 procyield | yield/sleep/exit 均经过 sched 四条断言 |
| 睡眠 | 单参数 chan | chan 与条件锁原子交接 |
| 容量 | 三槽 | 十槽，恰好容纳 shell、bench 父、八子 |
| 策略 | 依次扫描 | 高优先级优先，同级轮转；低级等待八拍提升 |

保留原 Lab3 页表、深拷贝 fork、失败回滚、两个 guard 和静态内核栈。新增静态结构与内嵌程序位于 kernel_end 之前，因此物理页预算随镜像增大相应减少，九页扣减不变。

## context 与 trapframe

swtch(old,next) 的两个参数在 a0/a1，官方汇编将 ra、sp、s0 到 s11 写入 old，再由 next 恢复同一组寄存器。context 字段顺序与偏移 0 到 104 一致。普通 C 调用约定允许破坏 caller-saved 寄存器，调用者会自行保留仍需使用的值，所以 swtch 只处理 callee-saved 现场。恢复 ra 后 ret 就是恢复执行点，不必单列 PC。首次 context.ra 指向 forkret，context.sp 指向私有内核栈顶。

用户态不是普通 C 函数调用，必须由 trampoline 保存完整用户通用寄存器到独立 trapframe，同时保存 epc。完整保存更多寄存器用于内核上下文也能实现，但增加存取开销且无此必要。

A 到 B 的栈路线是 A 用户栈 → A 内核栈（uservec）→ CPU 调度器栈（swtch）→ B 内核栈（swtch）→ B 用户栈（userret）。调度器栈不属于待回收进程，exit 后只有父 wait 或调度器在其他栈上调用 freeproc。

## 锁与中断约定

spinlock 使用原子交换与内存屏障，并记录持锁 CPU。push_off/pop_off 将嵌套深度和最外层进入前的中断状态存到 CPU 中。mycpu 要求关中断；myproc 自行短暂关中断读取当前指针。单核验收使用一个 CPU 槽，不声称支持 SMP。

sched 要求：持 p->lock、noff==1、状态不为 RUNNING、中断关闭。切换前后保存恢复 intena。进程持锁切回调度器，由调度器解锁；调度器持锁切入进程，由恢复后的 yield/sleep 或首次 forkret 解锁。这个交接使 RUNNABLE 发布和离开内核栈处于同一保护区间。

freeproc 只清除锁之后的进程数据，不能抹除正持有的锁。父子关系由 wait_lock 保护，统一先 wait_lock 后进程锁。fork 先构建 USED 子进程，释放子锁后登记父子关系，再发布 RUNNABLE。exec 保持基础优先级及累计统计；fork 继承 tickets/基础优先级，统计、等待历史重新初始化。

输入中断持 input.lock 写缓冲并唤醒；read 持同一锁检查条件。时钟持 tickslock 更新 ticks 并唤醒。wakeup 跳过当前进程，逐个持目标锁改状态。调度扫描在关中断下获取 tick 快照，不在持进程锁时获取 tickslock，避免锁序反转。内存分配与系统调用仍不启用内核抢占，沿用单核分配器保护条件。

## 睡眠与状态迁移

sleep 调用者持条件锁 → 获取当前进程锁 → 释放条件锁 → 设置 chan/SLEEPING → sched → 清 chan → 释放进程锁 → 重新获取条件锁。条件在 while 循环中重查。

```mermaid
stateDiagram-v2
    UNUSED --> USED: allocproc 持进程锁
    USED --> RUNNABLE: fork或userinit 持进程锁
    RUNNABLE --> RUNNING: scheduler 持进程锁
    RUNNING --> RUNNABLE: yield 持进程锁
    RUNNING --> SLEEPING: sleep 条件锁交接至进程锁
    SLEEPING --> RUNNABLE: wakeup 持目标进程锁
    RUNNING --> ZOMBIE: exit 持wait_lock及进程锁
    ZOMBIE --> UNUSED: wait或scheduler 持wait_lock及进程锁
    USED --> UNUSED: 分配失败回滚 持进程锁
```

wait 持 wait_lock 扫描子进程，无僵尸则 sleep(parent,&wait_lock)。exit 持 wait_lock 唤醒父进程，获取自己的锁后置 ZOMBIE，释放 wait_lock 才 sched；c->proc 由调度器清空。遗孤解除父关系，退出后由调度器回收，不额外引入 init。

丢失唤醒错误交错：父进程检查子进程未退出 → 先释放 wait_lock → 子退出并 wakeup，但父仍 RUNNABLE → 父随后登记 SLEEPING → 子已 ZOMBIE，父永久等不到这次退出事件。LAB4_LOST_WAKE 默认关闭，仅将 wait 的锁序倒置，插入文档的延迟，并显式 yield 保证单核关中断环境下子进程确实插入执行。console 与 tick 睡眠不注入。实验以 bench 第一轮阻塞复现，Ctrl-P 可观察父 state=4、子 state=5。它是故障复现模式，不是通过验收的内核配置。

## ID9 策略

每次用户态时钟中断后让出一次，时间片为一拍。当前 nexttick 使用 1000000*LAB2_TICK 个 time CSR 计数设置期限，个人 LAB2_TICK=1；QEMU 10MHz 下约 0.1 秒。全局 ticks 对每次时钟事件加一，cpu_ticks 和 last_slice_ticks 只在 usertrap 时钟分支加一，内核态时钟不计 CPU 统计。每次分发清零 last_slice_ticks。

策略字段直接放 struct proc。base_priority 为 0/1，setickets(1) 设低、setickets(n>=2) 设高，同时完整保存 tickets；非法 n<1 返回 -1。该复用方式由说明书允许，不改变课程调用号或用户桩。新进程默认高优先级；默认 tickets=7+学号%13。

只有 RUNNABLE 期间参与等待：yield、wakeup、fork 发布时记录 ready_since。有效优先级为 base_priority 或 (ticks-ready_since>=8)。低级最多提升到高级；运行后恢复基础待遇，下次就绪重新计时。睡眠不累计等待。扫描从 rr_idx+1 开始，同级不覆盖首个候选，防止固定槽位独占。扫描与最终选择之间保持单核关中断，没有第二个调度者改变候选；不持额外队列锁跨 swtch。

两个策略用例在 user/priority_test.c：短三拍窗口观察高优先级独占；后续四个十二拍窗口逐一断言低级都有新 CPU tick。这两项可分别拒绝纯轮转与无老化的严格优先级实现。父子使用同一硬件截止时刻并在存活期采样，无需管道或 kill。硬件计数决定实际负载截止时间，统计仅用于观测。

## 系统调用

pause(n) 持 tickslock 保存起始拍数，在循环中 sleep，n<0 返回 -1、0 立即成功。schedstat 支持 -1 自身和其他存活进程，拒绝 USED/UNUSED/ZOMBIE；锁内复制统计到局部变量，释放后经 usercheck/copyout 写回。time_rdtime 返回 r_time 原始计数。setickets 是调用进程配置。kill 为可选，本次未实现；课件讨论的 killed 路径没有被伪造加入。

## 构建与验证方式

在 WSL 项目目录执行：

```sh
cd /home/myunixuseraccount/oslab/2024302181049-kernel
make -j4 kernel
make qemu
```

手动运行 alt、lab4check、bench、priority_test。Ctrl-P 打印进程状态和原 ABI 的页表块。Ctrl-A 后 X 退出 QEMU。

自动验收复用课程 inject_uart.py：

```sh
python3 support/inject_uart.py --tree . --script tests/lab4-mechanism.txt --log tests/lab4-default.log
python3 support/inject_uart.py --tree . --script tests/lab4-policy.txt --log tests/lab4-policy.log
python3 support/inject_uart.py --tree . --script tests/lab4-stress.txt --log tests/lab4-stress.log
python3 support/inject_uart.py --tree . --script tests/lab3-official.txt --log tests/lab4-lab3-official.log
python3 support/inject_uart.py --tree . --script tests/lab3-check.txt --log tests/lab4-lab3-check.log
python3 support/inject_uart.py --tree . --script storm.txt --log tests/lab4-lab2-regression.log
python3 support/inject_uart.py --tree . --script tests/lab3-dump.txt --log tests/lab4-dump.log
```

原工具等待 "$ "，而赠送 shell 为 "sh> "，启动会固定出现 boot TIMEOUT；以实际 sh>、EXPECT 失败零条和进程退出码为准。bench 使用 v2 真实源码的 100 轮、8 子进程与 PASS: bench，不沿用说明书旧的 16 轮描述。彩票和步长测试原样接入构建，其比例判据不适用于 ID9。

机制阶段使用 make -j4 LAB4_RR=1 kernel；故障复现用 make -j4 LAB4_LOST_WAKE=1 kernel 后运行 tests/lab4-lost-wake.txt。两个开关默认均为 0；配置 stamp 会触发重建。结束后必须执行 make -j4 kernel 恢复默认配置。

## 验证记录

已完成轮转机制用例：alt、lab4check、bench，全部 EXPECT 通过。ID9 首轮结果 priority_boundary=3:0，四个老化窗口低级增量为 1、2、1、1，PASS: priority9；同会话 bench 八子回收通过。故障复现观察到 bench 父进程 SLEEPING，立即退出的子进程 ZOMBIE，父进程未产生 bench 结果。默认配置的 alt、lab4check、bench、priority_test 已再次通过；Lab3 官方 badaccess 的 TEST-3a/3b、memcap 的 TEST-4，以及完整 lab3check 全部通过，退出后 hi 正常。memcap 当前为 2035 chunks，减少来自内核静态数据与镜像增加，未改变配额宏。

原 storm.txt 的 13 条 EXPECT 全部通过。页表重放逐行 fullmatch 检查 L2/L1/LEAF 格式、层级地址与页对齐、四位权限、VA 顺序、两个 guard 无映射，并确认首次与重放 sh 页表完全一致。六个默认会话日志均与 expect_banner.txt 起始字节完全一致，未发现 FAIL 或 panic。

LAB3_SELFTEST=1 资源审计已输出完整检查通过：OOM 的 sbrk/fork/exec 失败计数保持不变；16 次 fork/wait（pid 11 至 26）每次回收后均为 32569 页，测试父退出回到 shell 为 32579 页。自测构建预算包含临时静态审计数组，不能与默认构建直接比较。

官方 swtch.S、syscall.h、user.h、usys.pl 及五个测试文件均与包内原件逐字节一致。自有改动的 git diff --check 通过；官方 swtch.S 原件本身含尾随空白，按只读要求保留。

最终已恢复默认 ID9 构建（RR、故障注入、Lab3 自测宏均关闭）。连续五轮 bench 的日志实际包含五组往返结果、五组 concurrent_children=8 和五个 PASS: bench，共完成 500 次往返及 40 个并发子进程回收，随后 hi 正常。检查实际输出数量以避免原注入器匹配历史缓冲造成误判。

## 答辩路线

main 初始化 → userinit 发布 sh → scheduler 选择与持锁 swtch → forkret 解锁 → usertrapret/userret 返回 U 态 → ecall 或时钟 uservec 保存现场 → syscall 或统计后 yield → sched 四条断言 → CPU 栈上的 scheduler → 再次分发。重点定位 kernel/proc.c、spinlock.c、trap.c、syscall.c 与 console.c。

最终默认内核 SHA256：`da70628bd6c9e6bccacf6be3b536bc45a6c902ded9eb5d5ec5d243518b0de8b8`。

## 验收后恢复记录

2026-11-16 用户确认本次验收全部通过。已撤销单优先级推演改动，恢复 scheduler 中的 tick 快照、两级有效优先级及等待八拍老化；保留同级轮转和默认关闭的验证开关。恢复后默认构建成功，tests/lab4-submit-policy.log 中 priority9 与 bench 均 PASS，返回 shell 后 hi 正常。单优先级推演代码不作为最终策略提交。
