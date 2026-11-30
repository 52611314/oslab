# Lab5 写时复制与 exec 参数栈设计笔记

学号 `2024302181049`。基线 `lab4-submit` 为 `596d8a5`，增量包合并标签 `lab5-start` 为 `72cc1fe`。验收环境为 WSL Ubuntu、RISC-V GNU 工具链和 QEMU `virt` 单核、128 MiB。

## 引用计数和所有权

方案 0 使用 Sv39 软件保留位。`PTE_COW` 位于 bit 8，表示该用户叶子原来可写。`PTE_RSW1` 位于 bit 9，记录本次 fork 建立三路及以上共享时参与的两个叶子。旧别名可以保留早期标记，真实共享度由 `refcnt` 给出。分离或独占恢复时清除当前叶子中的两个标记。`walknew()` 的 `NEW_TABLE` 同样使用 bit 9，它只出现在非叶子项的映射事务中，`finishmap()` 只在该位置处理临时标记。

| 方案 | 空间、复杂度与互斥 |
|---|---|
| 0．PTE 软件位 | 硬件给每个 PTE 两个 RSW 位。COW 使用一位后剩一位，只能表达是否出现三路共享。访问单条 PTE 是常数时间，跨地址空间维护一致计数还需要定位所有别名并同步多张页表。`kfree(pa)` 只收到物理地址，页表页和 trapframe 也有独立所有权，因此分配器仍以全局数组回收。 |
| 1．全局物理页数组 | 按 `(pa - KERNBASE) / PGSIZE` 索引。32768 个 `uint16` 占 64 KiB，单次增减和查询均为 O(1)。引用、位图和统计使用 `kmem.lock`，最后一个引用减至零时在同一临界区内完成填充和归还。 |
| 2．反向扫描进程页表 | 逐次扫描的开销取决于进程数及其已分配页表项，持有各进程锁时还需避免锁序交叉。用户叶子覆盖不了页表页等所有分配对象。分配器保留全局数组，可以在释放路径执行 O(1) 的计数更新。 |

| 场景 | 代码位置与引用变化 |
|---|---|
| 分配 | `kernel/kalloc.c` 的 `kalloc()` 在位图清除空闲位时设 `refcnt=1`。`kinit()` 直接把计数为 0 的可用页标入空闲位图。 |
| fork | `kernel/vmm.c` 的 `uvmcopy()` 每成功挂入一条子映射就 `kref_inc(pa)`。全部子项建成后才提交父 PTE 并 `sfence_vma()`。子页表构建中途遇 OOM，由 `procfork()` 的 `freeproc()` 清除已完成映射，父项仍保持原值。 |
| 分离 | `cow_alloc()` 先分配并复制完整页，再更新 PTE、刷新 TLB，最后 `kfree(old_pa)`。旧份减一，新份初始为一。独占恢复只改权限和清 TLB。 |
| 解映射 | `uvmunmap()` 供堆收缩等路径拆除映射，`uvmfree()` 供回收和装载失败路径释放整棵页表。普通所有权经 `kfree()` 减一，最终一次释放才填充 `0x5a` 并归还位图。 |

`pmc(0)` 在完成新物理页复制后增加，`pmc(1)` 只在引用 `1 → 2`、`2 → 1` 时更新。两项均可在锁内以常数时间读出。配额按进程生命周期累计，子进程各自从 0 开始，`exec` 延续本进程的次数。第 185 次成功复制时打印一次告警，后续继续分配。

## COW 三张 PTE 快照

以下快照跟踪同一个初始可写数据页。`W` 为 `PTE_W`，`C` 为 `PTE_COW`。

```text
1. fork 完成
父 PTE [W=0 C=1] ─┐
                   ├─ PA0 [refcnt=2]
子 PTE [W=0 C=1] ─┘

2. 子进程先写
父 PTE [W=0 C=1] ──── PA0 [refcnt=1]
子 PTE [W=1 C=0] ──── PA1 [refcnt=1]    pmc(0) +1

3. 父进程随后写
父 PTE [W=1 C=0] ──── PA0 [refcnt=1]    原地恢复
子 PTE [W=1 C=0] ──── PA1 [refcnt=1]
```

用户写通过 `usertrap()` 的 `scause == 15` 分支取得 `stval`。`cow_alloc()` 检查 `TRAPFRAME` 以下地址、有效用户可读叶子和写入权限。普通只读代码、保护页空洞与非用户页被拒绝。成功时原 `epc` 保持原值，恢复用户态后重试该条存储指令。已标记 `killed` 的进程按本学号语义完成当前处理，随后由 `usertrap()` 的统一出口调用 `procexit(-1)`。

内核经物理恒等映射写用户缓冲时，硬件不会替 `copyout()` 产生用户态写缺页。`usercheck()` 先验证完整区间，再对可 COW 的页恢复写权限或分离。`copyout()` 复用这一入口，覆盖控制台读取、`wait` 退出码和 `schedstat`。替换或撤销 PTE 后用 `sfence_vma()` 使本核旧翻译及旧写权限失效。跨页写遇到坏地址时，校验在用户缓冲写入前失败。

跳板 `TRAMPOLINE` 由内核镜像共享映射，进程各自拥有 `TRAPFRAME`。这两页由 `uvmcreate()` 在高地址单独装配。`uvmfree()` 只拆映射，trapframe 的物理页归 `freeproc()` 负责。在 `kernel/trampoline.S` 的 `uservec` 中，`li a0, TRAPFRAME` 后第一条 `sd ra, 40(a0)` 就要写入当前进程现场。共享该物理页会覆盖彼此的用户寄存器，撤销其写位会让这条 S 态存储指令在寄存器保存期间再次触发异常。

## 单核实作与双核推演

当前单核在用户态抢占，COW 分离在内核中串行，分配器的共享状态由 `kmem.lock` 保护。双核需要把同一物理页的 COW 判定、映射替换和旧引用归还串成一个临界区。例如 hart A 获得 COW 锁后读到 2，复制、更新自己的 PTE、归还旧引用并释放 COW 锁。hart B 随后读到 1，原地恢复。只给 `kref_get()` 和 `kfree()` 各自加锁时，两核仍可能在任一方归还前都读到 2，造成多一次复制。双核设计还需保护页表所有权、规定 `cow_lock → kmem.lock` 的锁序，并在同一页表可能驻留于多核时处理跨核 TLB 失效。

漏加一次共享引用会让原页在最后一个真实使用者退出前被填充并重分配。漏减一次会使空闲页无法回收。若两核无锁地从 1 各读一次并各写 2，三个引用会被误记成两个。两个进程相继拆映射后，第三个仍能看到已回收的物理页。

`zerocopy` 中，子进程组装 `argv` 时可能先写共享栈，也可能由父进程先触发。同一栈页只在首次分离时复制，其余继承的映射由 `exec` 换页表时释放。实测增量为 1，满足课程 `≤ 2`。`cowpair` 同时写共享栈和堆，两个物理页各复制一次，后写者原地恢复，实测增量为 2。

## exec 参数与寄存器交接

`sys_exec()` 通过 `copyinstr()` 和 `copyin()` 从旧用户空间读取名称、参数向量与字符串。字符串存入一页临时物理缓冲，向量最多接受 `MAXARG=32` 个非空指针，之后必须读取到 NULL 哨兵。`exec(name, NULL)` 表示空参数列表。`procexec()` 用内嵌程序表与 ELF 元数据建候选地址空间，保留两页 guard，将字符串与 `argv[0..argc]` 自栈顶向下写入并做 16 字节对齐。两层失败路径分别释放候选页表和临时缓冲。在提交时 `tf->sp` 与 `tf->a1` 同指 `argv[0]` 的槽位，系统调用分发将 `procexec()` 返回的 `argc` 写入 `tf->a0`。用户库入口 `start()` 调用 `main(argc, argv)`。

当前 `echo` 的生成元数据给出 `memsize=0x20d0`。页对齐后加两页 guard 和一页栈，栈顶为 `0x6000`。据装配规则，`echo hi` 在进入用户入口时的栈布局为

```text
0x5ff0  "echo\0"
0x5fe0  "hi\0"
0x5fd8  8 字节对齐间隙
0x5fd0  argv[2] = 0
0x5fc8  argv[1] = 0x5fe0
0x5fc0  argv[0] = 0x5ff0  ← sp、a1
a0 = 2
```

新版课程 Shell 在分词前通过只链接给 `sh` 的 `gets` 包装函数移除行尾 CR/LF。课程 `sh.c` 和公开用例保持原件，普通 `exec` 参数保留原字符串。

## 构建与验证

在内核目录内运行。串口驱动需要 `fs.img`。如从源码归档全新构建且没有该文件，可用 `truncate -s 1M fs.img` 创建驱动使用的占位镜像。

```sh
make -j4 kernel
python3 support/inject_uart.py --tree . --script tests/lab5-official.txt --log tests/lab5-official.log
python3 support/inject_uart.py --tree . --script tests/lab5-cowtest.txt --log tests/lab5-cowtest.log
python3 support/inject_uart.py --tree . --script tests/lab5-vmtest.txt --log tests/lab5-vmtest.log
make -j4 LAB3_SELFTEST=1 LAB5_SELFTEST=1 kernel
python3 support/inject_uart.py --tree . --script tests/lab5-oom.txt --log tests/lab5-oom.log
make -j4 kernel
```

默认构建关闭两个启动自测标志。串口驱动的初始探测等待 `$ `，本内核提示符为 `sh>`，验收以脚本中的 `EXPECT sh>` 及后续功能断言为准。

| 项目 | 结果 |
|---|---|
| `zerocopy` | `T5-1 PASS`，实测增量 `1`。 |
| `cowpair` | `T5-2 PASS`，实测增量 `2`。 |
| `echo hi` | 输出 `hi` 与 `T5-3 PASS: argc=2 argv[0]=echo aligned`。多参数及连续命令也通过。 |
| `cowtest` | 单页用例让父子交替先写，在同一轮内各自写入并核对隔离和回收。另检查四子进程回收、只读代码写保护、跨页 `argv`、非法指针和栈溢出。配额用例写 190 个共享页，在第 185 次复制告警一次。`cowtest uart` 检查内核写入共享输入缓冲的隔离。 |
| 内核自测 | 引用按 `1 → 2 → 3 → 2 → 1 → 0` 守恒。三路共享标记、独占恢复和预置 `killed` 时完成一次复制均通过。子表构建遇 OOM 保持父 PTE，COW 缺页遇 OOM 保持映射、引用和复制计数。详见 `tests/lab5-oom.log`。 |
| Lab4 回归 | ID 9 优先级与老化检查通过。同一会话连续五次 bench 均通过，每轮并发回收 8 个子进程。详见 `tests/lab5-lab4-policy.log` 和 `tests/lab5-lab4-stress.log`。 |
| Lab3 回归 | `badaccess` 两项通过。`memcap` 在 2034 个 64 KiB 分配后按预期报错，已有页可用。自有 `lab3check` 全部通过，连续 16 次回收时空闲页数均为 32544，回收整个测试进程后回到 32555。页表导出通过。详见 `tests/lab5-lab3-official.log`、`tests/lab5-lab3-check.log` 和 `tests/lab5-dump.log`。 |
| Lab2 回归 | `storm.txt` 的 13 项断言全部通过，覆盖 Banner、未知系统调用、字符流、连续命令和输入溢出。详见 `tests/lab5-lab2.log`。 |

Lab3 增量包提供 `badaccess` 和 `memcap`。本工程补写 `vmtest` 以落实 Lab5 要求的同名回归命令，可直接从 Shell 运行。它检查堆跨页访问、收缩后撤销映射、两页栈下保护区及特殊页权限。低内存回滚由 `vmselftest()` 和 `lab3check` 覆盖。预置 `killed` 的顺序由内核自测调用与正式缺页路径共用的处理函数验证。

复核版本将 `pmc` 的处理提取为 `sys_pmc()`，由现有系统调用分发器按 26 号调用。修订后的 `vmtest` 与 `cowtest` 均通过。复测 `zerocopy` 和 `cowpair` 的复制增量仍为 1 和 2，`echo hi` 的参数校验、内存耗尽回滚及 Lab4 调度回归也通过。复测串口输出保存在工程的 `tests/lab5-review-*.log`。
