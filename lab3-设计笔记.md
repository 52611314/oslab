# Lab3 设计与验收笔记

依据：tlab3 的 V3.1 说明书、v2 增量包、预置接口及原版 badaccess/memcap。参考对话仅作为背景。全程禁止 Git 操作，tlab3 原材料只读。

## 实现前的约定

用户虚拟地址从 0 开始：代码 RXU、只读数据 RU、数据/BSS RWU，随后两个未映射 guard 页、一个 RWU 栈页，栈顶也是初始堆边界，堆向上增长。顶端 TRAPFRAME 为每进程私有 RW（无 U），TRAMPOLINE 为共享 RX（无 U）。派生用户链接脚本将不同权限的段按页分隔；原始链接脚本和内嵌表 ABI 不变。

普通用户页和中间页表由地址空间拥有；trapframe 由进程单独拥有；trampoline 属于内核镜像，不可释放。mappages 不拥有传入的数据页，失败仅撤销本次映射及新建中间页表，调用者仍负责数据页。exec 先构建候选页表，成功后一次替换；失败释放候选空间，旧空间保持有效。退出后的进程由 wait 回收，内核栈为静态槽内存，在自己的栈上运行时绝不释放或清零。

位图按最低空闲物理地址分配，释放 O(1)。页范围为 [PGROUNDUP(kernel_end), PHYSTOP - LAB3_MEMCAP_DELTA * 4096)，因此排除全部内核占用后再扣九页。所有页表、trapframe、用户页共享此预算。正常 OOM 返回失败，不 panic。

## 编码前归档的两组自测

1. guard：子进程读取/写入当前栈页下方的两个保护页，父进程 wait 必须得到非零退出状态，随后 shell 仍可运行。
2. 跨页复制：sbrk 申请至少两页，令缓冲从第一页末尾开始跨入第二页，write 必须完整输出；再对跨页 read、非法第二页以及向只读代码页 copyout 做检查。

## 基线核对

当前 Lab2：start 置 satp=0；Makefile 将用户 .text 重定位到 0x81000000；procs[2]；每进程 image[65536]；调度时整块搬运；LAB2_TRAPFRAME=0x87fff000；时钟只续期、不抢占。argstr/write/read/wait 直接解引用用户指针。已有 user_meta.py、support/inject_uart.py、storm.txt 和官方 Lab2 测试。

course_sid.h 是个人参数唯一来源：LAB3_ALLOC_ORDER=0、LAB3_GUARD_PAGES=2、LAB3_MEMCAP_DELTA=9。

## 文件变更及边界

| 文件 | 修改理由 |
| --- | --- |
| `Makefile`、`tools/user_meta.py` | 自有构建适配：恢复 VA 0，生成权限分离的派生脚本，提取真实入口、各段边界及 BSS，补全内嵌镜像依赖，按程序分别命名库对象以支持并行构建 |
| `kernel/kalloc.c`、`kalloc.h` | 新增位图物理页管理及空闲计数 |
| `kernel/vmm.c`、`vmm.h` | 新增三级页表、映射事务、释放、内核映射、用户复制及 dump；默认关闭的阶段自测放在同一实现文件内 |
| `kernel/proc.c`、`proc.h` | 三个槽；独立页表/trapframe；深拷贝 fork、事务 exec、sbrk、睡眠与回收；删除镜像搬运 |
| `kernel/trap.c` | 高地址 trampoline 返回、真实 satp、用户页故障终止及基本时钟让出 |
| `kernel/syscall.c`、`console.c`、`console.h` | 受控用户复制、sbrk 接线、Ctrl-P dump；保持原字符流/环形缓冲及睡眠唤醒 |
| `kernel/main.c`、`start.c`、`lab2.h` | 接入初始化，更新启动注释和陷阱接口；删除过期 Bare 地址常量 |
| 删除 `kernel/bare/memlayout.h` | 自编的固定物理 trapframe 编译适配已失效，不再参与跳板构建 |
| `kernel/trampoline.S`、`riscv.h` | 按合并说明原样覆盖为官方 v2，字节比对一致 |
| `user/badaccess.c`、`memcap.c` | 原样复制官方测试，字节比对一致 |
| `user/lab3check.c`、`tests/lab3-*.txt` | 说明书要求的两组自测，及相关生命周期、OOM、并发、重放注入会话；均复用现有注入工具 |
| `lab3-设计笔记.md`、`tests/lab3-*.log` | 设计解释与实际运行证据 |

自动生成的 `user-flat/user.lab3.ld`、用户 ELF/bin、`kernel/user_meta.h`、`userimg.S`、对象和内核镜像随构建更新。原始 `user/user.ld`、`kernel/kernel.ld`、`Makefile.upgrade`、`course_sid.h`、`kernel/vm.h`、用户库与系统调用桩接口、`swtch.S`、赠送 shell/spin、原注入工具、`storm.txt` 均不修改。shell 与 Lab2 赠送原件本来已有差异，本次保留当前版本，没有覆盖。没有执行任何 Git 操作；没有修改 tlab3 或 Lab0 图纸。

## 用户地址布局及权限

实际首个 sh 的布局如下，区间右端不包含在内：

| VA 范围 | 内容 | dump 的 perm |
| --- | --- | --- |
| `0x0–0x1000` | text 和本页尾部填充 | `r-xu` |
| `0x1000–0x2000` | rodata 和本页尾部填充 | `r--u` |
| `0x2000–0x3000` | 数据/BSS（sh 的 64 字节 buf） | `rw-u` |
| `0x3000–0x5000` | 两个 guard 页，不分配物理页 | 无 PTE，无 LEAF 输出 |
| `0x5000–0x6000` | 一个用户栈页，sp 从 `0x6000` 向下使用 | `rw-u` |
| `0x6000` 起 | 堆；初始没有堆页，sbrk 向上扩展 | `rw-u` |
| `0x3fffffe000–0x3ffffff000` | 私有 trapframe | `rw--` |
| `0x3ffffff000–0x4000000000` | 共享 trampoline | `r-x-` |

其他程序按真实 program_end（BSS 末尾向上页对齐）计算 guard、栈和 heapbase，不硬编码 sh 的低地址。`sz` 是当前堆的字节边界，`heapbase` 是允许收缩的下限。guard 的无效 PTE 令用户读/写产生 scause 13/15；`usertrap` 的用户异常分支打印原因并 `procexit(1)`，父进程 wait 得到非零状态。未映射洞在复制和释放中跳过。

派生脚本从课程原件生成，在 rodata、data 前页对齐，收集 `.srodata*`、`.sdata*`，BSS 前按 8 字节对齐。独立元数据包含 entry、text_end、ro_start/end、rw_start、data_end、bss_start、memsize；它不扩展 `_uprog_table`。原表的 start/end/name、8 字节对齐、二零结束及二进制紧随表项的组织方式完全保留。装载器逐页分配清零后，从平铺镜像复制已有文件字节，未占文件字节的 BSS 保持零。

真实入口来自 ELF e_entry，而非假定为 0：实际 `lab3check` 的 entry 为 `0x1c`，text_end 为 `0xe38`，data_end 为 `0x2004`，bss_start 为 `0x2008`，memsize 为 `0x200c`；该程序已经成功执行并检查初始化数据和零 BSS。

## 物理页分配顺序与配额

`kalloc.c:21` 的 kinit 使用 `PGROUNDUP(kernel_end)`，不是传统 xv6 的 end。分配区间止于 `PHYSTOP - 9*4096`，末尾九页从不进入空闲位图。分配器元数据、启动栈、三个静态内核栈、内嵌用户镜像、跳板、静态测试数组（仅自测构建）都在 kernel_end 之前，全部排除。

最终默认 ELF 的 `kernel_end=0x80012d08`，首个托管页为 `0x80013000`；由此算得初始预算 `32768 - 19 - 9 = 32740` 页。此数包含之后将分配的内核页表页、用户页表页、用户页和 trapframe，不能把这些再当成额外免费资源。自测构建有约 256KiB 的临时指针数组，因此预算比默认构建小，测试比较的是各自构建的真实边界。

位图共 512 个 uint64，约 4KiB，1 表示空闲。scanword 指向可能含最低空闲位的字，kalloc 从最低字的最低位取页；释放低页时下调提示位置，因此释放顺序任意仍满足升序。单页回收做固定大小垃圾填充和 O(1) 位操作；分配最坏扫描 512 字加 64 位。与之比较，有序链表分配 O(1)、有序插入释放 O(n)，万页逐页回收会成为 O(n²)；位图避免该退化。分配清零防止跨进程残留数据，回收填充 0x01 便于发现悬挂引用。正常耗尽只返回 NULL。

仅实现本学号要求的升序规则，编译期检查 LAB3_ALLOC_ORDER，未添加其他个人分配策略。

## 页表所有权与回滚

`vmm.c:14` 的 walknew 返回叶子 PTE 的地址，便于调用者设权限、拆映射，而非返回叶子 PA。三级索引使用官方 PX 宏；本实现只建 4KiB 叶子，中间项只有 V、没有 RWX。公开 walk 的单次路径最多新建两页；第二次申请失败时按逆序撤销本次路径申请。

`vmm.c:71` 的 mappages 接受页对齐 VA/PA/长度，检查上界及溢出，拒绝 W 无 R 和重复映射。重复映射返回 -1，不覆盖、不因正常错误停机。映射事务使用非叶 PTE 的软件 RSW 位 9 标记新表；完成时仅遍历本次区间涉及的分支。成功清除标记；失败先清掉本次已装入的叶子，再递归拆除并释放带标记的新表。旧叶子及预先存在的空中间表都保留。该标记不出现在最终页表或 dump 权限中。

| 资源 | 正常释放者 | 失败时职责 |
| --- | --- | --- |
| mappages 新中间表 | 地址空间 | mappages 回滚本次新表 |
| 调用者传入的待映射数据页 | 映射所属地址空间 | mappages 不释放；调用者 kfree 未挂入页 |
| uvmalloc 成功挂入的新用户页 | 地址空间 | uvmalloc 拆除本次成功前缀并释放数据和空表 |
| fork 部分复制的用户页 | 子地址空间 | procfork 销毁完整候选子空间；未挂入的当前页由 uvmcopy 释放 |
| exec 候选页 | 候选地址空间 | procexec 销毁候选，旧页表/边界/trapframe 内容不变 |
| trapframe 物理页 | 进程 | freeproc 单独释放，uvmfree 只拆特殊映射 |
| trampoline 物理页 | 内核镜像 | 所有进程只拆共享映射，绝不 kfree |
| 静态内核栈 | 进程槽所在内核镜像 | 无动态释放；只有其他栈上的 wait/scheduler 才能清空槽 |

`uvmunmap` 先将 PTE 置零并刷新，再回收物理页；随后从叶表向上回收空表。`uvmfree` 先拆特殊两页，再递归释放普通叶子和页表，天然跳过 guard，不依据连续映射假设释放。单核且内核路径关中断，不存在同时修改页表的第二个执行者。

自测把真实空闲页消耗至 2 页，保留 VA 0 的旧映射和另一个预先存在的空表。在 `(1GiB + 0x1ff000)` 开始映射两页：第一页恰好耗掉 L1/L0 两页，第二页跨 2MiB 需要第三个表页并失败。断言空闲页恢复为 2、新根分支消失、旧叶子和旧空表不变。另测第二页碰到旧映射时回滚第一新页，以及公开 walk 只剩一页时的分配失败回滚。没有修改配额宏。

## 内核页表、satp 与跳板

`vmm.c:266` 的 kvminit 恒等映射完整 `[KERNBASE, PHYSTOP)`，而不是只映射镜像。课程 kernel.ld 未提供 etext，按说明书允许的阶段方案将内核 RAM 映射为 RWX、无 U；最终 ELF 的 RWX LOAD 警告与此课程约束一致。UART 为 RW、无 U；PLIC 映射实际访问的 priority 页、S enable 页、S threshold/claim 页，覆盖所有当前驱动访问。

不映射 CLINT：时钟只用 rdtime/stimecmp CSR，未直接访问其 MMIO。三个内核栈保留静态数组及内核 RAM 恒等映射，不用 KSTACK 高地址宏，也不额外实现内核栈 guard。这是说明书明确允许的架构选择。

实际 trampoline/uservec 物理地址为 `0x80003000`，userret 为 `0x8000309c`；ELF 的 LOAD 段包含 trampsec，段标志 AX、对齐 4096，完整跳板页早于 kernel_end。运行时 kvminit 还检查 trampoline 页对齐、userret 在页内、整个页在 kernel_end 之前，故不会被当空闲页分配。内核和所有用户页表把这同一物理页映射到 `TRAMPOLINE=0x3ffffff000`。

satp 使用官方 `MAKE_SATP(pt)`：MODE=8 位于高四位，PPN=物理根地址右移 12。启动启用内核分页前后执行 sfence.vma；内核映射恒等保留当前 C 代码、栈和数据，故启动时可以在 C 中启用。用户返回则不同：用户页表没有普通内核代码映射，必须先间接跳到高地址 `TRAMPOLINE+(userret-trampoline)`，由官方跳板汇编切用户 satp、刷新 TLB、恢复寄存器、sret，绝不能在普通 C 中切成用户页表后继续取指。

陷入时跳板直接保存到私有 TRAPFRAME，从中读取内核 satp、内核栈和 usertrap 地址，切回内核页表并刷新。`trap.c:49` 的 usertrap 第一件事保持 `stvec=kernelvec`；返回前才重新指向高地址 uservec。usertrapret 每次填写内核 satp/sp/trap/hartid，设置 SPP=0、SPIE=1 和 sepc。官方跳板负责切换两侧的 sfence.vma，返回路径另有 fence.i 保证新程序取指一致。

页表修改与拆除也刷新本核 TLB，防止旧翻译/旧权限访问已回收物理页。本实验只用 hart 0；多核需要跨核心 shootdown，未在本实验实现。A/D 由本次 QEMU 的硬件页表遍历维护；fork 保留已有标志，dump 只打印 RWXU，不输出 A/D。

## 进程与 sbrk

struct proc 移除 64KiB image 和内嵌 tf，新增 pagetable、trapframe 指针、heapbase、sz；内核 context/swtch 与独立内核栈继续复用。三个槽是 badaccess 的 shell→测试父→测试子所必需的最小数量。allocproc 建 trapframe 和只含两特殊映射的页表；fork 深拷贝 `[0,sz)` 中所有有效普通用户页，代码也复制物理页，保留权限。trapframe 单独分配并复制寄存器；trampoline 始终共享。

exec 先查原 ABI 表和独立元数据，创建候选页表，装载、清零并映射栈。全部成功后才替换 pagetable/heapbase/sz、重建 trapframe，并释放旧空间；失败不动旧 tf。构造候选时可以把同一个私有 trapframe 页暂映射到两个页表，但旧内容直到提交才被修改。exit 仅保存退出码、置 ZOMBIE、唤醒父进程并切回调度器；wait 在父栈上拷贝状态后释放子资源。遗孤退出后在调度器栈上回收，避免三槽被遗留占满。

`proc.c:214` 的 procsbrk：正 n 从 PGROUNDUP(old) 起即时分配，完全成功才更新 sz；失败撤销所有新页/页表，old 不变。负 n 以 int64 处理 INT_MIN，拒绝低于 heapbase，释放 `[PGROUNDUP(new),PGROUNDUP(old))`，不碰栈或 guard。零返回现边界。页内不足整页的剩余字节仍由相同叶 PTE 管理，边界按字节记录。

**资料冲突处理**：《能力目标与接口约定》§1.6 写“返回新边界”，但官方 memcap 把返回值当新增区域起点并立即写满 CHUNK；badaccess 也用此返回地址定位越界位置。因此采用成功返回 old、内部更新为 new 的行为，保持原测试不变。SBRK_LAZY 和 SBRK_EAGER 均执行即时分配；没有缺页补页、COW 或 Lab5 延迟分配。

## 直接用户访存审查

| 原路径 | 当前处理 |
| --- | --- |
| exec 名称 `*(char *)(addr+i)` | syscall 的 argstr 每字节 copyin；检查加法上界，保留 CR/LF 终止语义；之后 procexec 只接收内核本地字符串 |
| write `((char *)addr)[i]` | 完整区间预检，分块 copyin 至 128 字节内核缓冲，再输出 |
| read `dst[copied++]=c` | 预检完整写权限；console 的地址参数为 uint64；copyout 成功后才消费环形缓冲字节 |
| wait `*(int *)status=...` | 非空指针先 usercheck(write)，回收前 copyout；失败不丢失子退出状态 |

usercheck 先用减法界定 `[0,TRAPFRAME)`，防止溢出，再按页检查 V/U/R，copyout 额外检查 W；只读代码页不会因内核使用物理恒等映射而被绕过。预检完再搬运，每次搬运至本页末尾，不假设相邻用户页物理连续。逐字节重新 walk 最简单但开销高，直接 memcpy 用户 VA 没有边界保护；本实现按页校验后在页内批量复制。read 为保留原输入消费语义仍逐字节 copyout，预检避免非法跨页请求消费前缀数据。

检索剩余指针转换后，允许的解引用仅有：PTE 翻译得到的物理页、kalloc 返回页、内核本地结构和可信内嵌表，以及已映射的 UART/PLIC MMIO。用户 VA 的参数没有再被直接转换成内核可解引用指针。exec 的 argv 继续保留 Lab2 可忽略约定，没有新增参数解析或 shell 功能。

## 观测、并发及 Lab0 对照

首次 sh 装配后、调度前自动 dump 一次。Ctrl-P 经 UART 中断触发 procdump，遍历所有在用进程并把各自页表交给同一个 dump_pagetable；没有硬编码只能观察 pid 1。dump 块内只有规定的 begin、L2/L1、LEAF、end；按 VA 升序、四位 RWXU，非叶 `----`。块外 pid 行用于区分进程。

说明书阶段四“验证方法”及能力约定§5.2明确要求“spin 与 sh 并发稳定运行”。因此在 Lab2 扫描调度器基础上，只增加用户态时钟事件时的 procyield 接线；系统调用内核路径继续关中断，不做内核抢占，没有 Lab4 策略字段、优先级或个性化策略。普通 `sh` 仍等待前台 spin，所以这条普通会话只能证明中断响应，不能证明两个 runnable 进程并发。

并发验收专用 `LAB3_BOOT_SPIN=1` 在启动时装配一个独立 spin，与 sh 同时可运行；默认关闭。spin 连续输出期间，sh 通过第三槽成功运行 pid 3、4、5 的三次 hi，然后 spin 继续输出。若只有串口回显而无进程让出，这三条 hi 不可能由 shell 执行，故该证据区别于键盘回显和父进程 wait。

已只读核对 `tlab0/os实践lab0-2-2.png`：图中两个顶部地址都标成 `0x3ffffff000`，trapframe 应是 `0x3fffffe000`；实际顶部根索引是 255、次级索引 511、叶索引分别为 510/511，而不是图中根 511 及中间 509/510。低地址 text、rodata、data 共用根 0/次级 0，以不同叶项区分；图中把 data 放在次级 1 不符合实际。图中 heap 在栈下方、两个 guard 分居栈两侧；本实验要求 heap 在栈上方、两个 guard 连续位于栈下方。新增了只读数据页的独立 RU 权限。

已只读核对 `tlab0/os实践lab0-2-1.png`：该图包含 init、shell、echo 的关系和 ftable/inode。本实现首进程就是 sh，不另建 init；只实现标准输入输出，未实现 ofile/ftable/inode/文件系统。KSTACK 高地址方案本次不采用，内核栈在内核镜像的恒等映射区。以上均只记录差异，不改图纸。

## 执行顺序与答辩定位

1. **启动**：`entry.S` 设启动栈，`start.c:51` 暂置 satp=0，设置 PMP、委托、S 时钟 CSR 后 mret 至 main；`main.c:27` 输出原 Lab1 Banner/printf 检查行。
2. **页表初始化**：`main.c:39` 依次 kinit→vmselftest（正式构建空实现）→kvminit→kvminithart；`kalloc.c:21/37/51` 解释页范围、取最低空闲位及回收；`vmm.c:14/71/97/138` 解释 walk、事务映射、失效后释放和递归销毁。
3. **shell**：main 接 procinit→trapinit→userinit→scheduler；`proc.c:39/63/107` 分配独立 trapframe/页表，按元数据装配 sh，自动 dump。`proc.c:130` 的 scheduler 不再搬运镜像，swtch 恢复新进程 context 后到 usertrapret。
4. **系统调用**：用户桩设置 a7 并 ecall；高地址 uservec 保存寄存器、切回内核页表；`trap.c:49` 第一件事切 kernelvec，保存 epc，ecall 加 4 后进 `syscall.c:33`；名称/缓冲经受控复制，fork/exec/wait/sbrk 接 `proc.c:166/63/181/214`。无输入时 `console.c:90` 睡眠，UART 唤醒；用户非法访存到 procexit，父 wait 回收。
5. **返回用户态**：`trap.c:71` 填内核 satp/sp、设 stvec/sepc/sstatus，然后经高地址间接调用官方 userret；汇编切用户 satp 并刷新、从私有 TRAPFRAME 恢复，sret 继续用户程序。用户时钟中断经 `trap.c:21/49` 续期并让出，再走同一返回流程。

## WSL 构建与验收命令

在 Ubuntu/WSL 终端执行（不含任何 Git 操作）：

```sh
cd /home/myunixuseraccount/oslab/2024302181049-kernel
make -j4 kernel
make qemu
# 交互中输入 hi / badaccess / memcap；Ctrl-P 重放页表；Ctrl-A 再 X 退出 QEMU。
```

默认内核完整验收：

```sh
make -j4 kernel
python3 support/inject_uart.py --tree . --script tests/lab3-official.txt --log tests/lab3-official.log
python3 support/inject_uart.py --tree . --script tests/lab3-check.txt --log tests/lab3-check-default.log
python3 support/inject_uart.py --tree . --script storm.txt --log tests/lab3-lab2-regression.log
python3 support/inject_uart.py --tree . --script tests/lab3-dump.txt --log tests/lab3-dump.log
python3 check_expect.py 2024302181049
```

注入工具原版等待 `$ `，课程 shell 实际提示为 `sh> `，所以固定先打印一次 `boot TIMEOUT`；各会话另有实际 Banner/sh> 断言。以 EXPECT 全部 PASS、失败 0 条及退出码 0 判断，不改赠送工具。memcap 会话在 EXPECT 前留四段 30 秒等待，避免原工具固定 10 秒超时造成误判；这不是内核死锁。

需要检查物理配额、映射回滚、失败调用与回收计数时：

```sh
make -j4 LAB3_SELFTEST=1 kernel
python3 support/inject_uart.py --tree . --script tests/lab3-check.txt --log tests/lab3-check.log
```

仅运行启动阶段验证时，可用 `make -j4 LAB3_SELFTEST=1 LAB3_VM_ONLY=1 kernel`，再注入 `tests/lab3-vm-stage.txt`；该模式在内核分页输出后停在 wfi，故没有 shell。并发验收：

```sh
make -j4 LAB3_BOOT_SPIN=1 kernel
python3 support/inject_uart.py --tree . --script tests/lab3-concurrent.txt --log tests/lab3-concurrent.log
make -j4 kernel
```

所有临时开关默认为 0；配置 stamp 记录编译选项及程序列表，切回默认命令会重编译，不会遗留带测试开关的旧对象。派生链接脚本、Makefile、元数据工具及完整程序列表都有构建依赖，旧 Bare 地址镜像不会被继续沿用。

## 实际验证记录

运行日期：2026-10-21，环境为现有 WSL Ubuntu、课程 RISC-V 工具链及 QEMU virt，128MiB、单核。

- 已通过阶段自测：对齐、全预算升序分配、整页清零、九页扣减、耗尽 NULL、逆序回收后计数恢复；中间页表 OOM、旧空表保留、重复映射及映射碰撞回滚、walk 自身失败回滚。`tests/lab3-vm-stage.log` 和自测内核 `tests/lab3-check.log` 均有 PASS。
- 已通过带资源审计的用户自测：两 guard 页各读/写四次均由内核结束子进程；跨页 read/write、跨页 exec 名称/状态写回、代码/rodata/non-U/溢出/缺失第二页拒绝；数据/BSS、fork 隔离、exec 缺失程序与 OOM 保留旧程序、字节级 sbrk/收缩下限/INT_MIN/LAZY 按 EAGER。
- `tests/lab3-check.log` 中 sbrk 多页 OOM 时剩 9 页，失败后仍为 9；全部耗尽后 fork/exec 失败仍为 0；释放 4 页后 exec 部分装配失败仍为 4；释放至 8 页后 fork 部分拷贝失败仍为 8，均输出 `LAB3-ROLLBACK ... PASS`。16 次 fork/wait 后每次均为 32584 页；测试主进程退出后回到原 sh 的 32594 页。
- 官方测试曾在自测构建运行通过；最终默认构建官方 badaccess 的 TEST-3a/3b 和 memcap TEST-4 也已输出 PASS，默认 memcap 为 2036 chunks，之后 hi 仍可运行。测试原文件保持字节一致。
- 已通过独立 spin 与 sh 的并发会话，三次 hi 得到 pid 3/4/5，spin 持续运行；`tests/lab3-concurrent.log` 保存实跑输出。
- 已核验官方 v2 两文件及官方测试副本、Makefile.upgrade、user.ld、spin、inject_uart.py 的字节一致性；已查看 ELF LOAD 段、trampsec 页对齐、真实 entry 与生成段元数据。

- 最终默认构建 `tests/lab3-check-default.log` 的全部用户自测已完成，退出后再次执行 hi 成功；默认不含资源审计打印或并发启动注入。
- 原 `storm.txt` 已通过全部 13 条 EXPECT：Banner、sh、hi、官方 badecall、bufstorm 四轮字符流/24 字节、十条连续 hi、spin、UART_CHECK 及超长输入；记录在 `tests/lab3-lab2-regression.log`，原脚本及原会话未修改。
- `tests/lab3-dump.log` 中有首次自动输出和 Ctrl-P 重放两块。临时严格解析逐行 fullmatch 规范格式，检查 L2/L1 管辖起始地址、VA/PA 对齐、VA 非降序、叶子权限恰为 `r-xu/r--u/rw-u/rw--/r-x-`，以及两个 guard 无 LEAF；两次 sh 页表完全一致，全部通过。
- 四个最终默认会话的日志起始字节均与原 `expect_banner.txt` 完全一致；原 `check_expect.py 2024302181049` 也通过形状检查。
- ELF 二次严格检查确认 trampsec 是可分配/可执行且 4096 对齐，整个跳板物理页在 LOAD 文件内容内，所有可分配节和 LOAD 内存占用不超过分配起点；默认配置无三个临时宏。最终默认内核 SHA256 为 `083edaa0ec22b5430faf438d87cce97ca0f93b122f50767233d8a9f698337a43`。

上述规定检查均已实际运行；没有未完成的 Lab3 明列验收项。以下范围以外的项目未声称验证。

范围限制：未做多核；未做 Lab4 个性化调度、COW、真正懒分配或文件系统；未修改 Lab0 图纸；未运行课程未提供的隐藏评分程序。内核代码/数据权限统一 RWX、静态内核栈未设高地址 guard，是文档允许且已明确记录的选择。
