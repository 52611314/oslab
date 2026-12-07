/*
 * lab1 初始骨架代码(自动生成): 系统启动与串口控制台输出。
 * 启动至此的前期初始化流程，需要由你在本实验中设计并实现。
 * 你需要实现: entry.S(start 前的 M 态准备可另置 start.c)、串口轮询输出、
 * 最小 printf。链接脚本 kernel.ld 带注释保留; 底层宏 riscv.h 完整保留。
 * 代码导读路线与设计引导问题详见《实验说明书(lab1)》。
 *
 * 两个环境注意事项(说明书 §2"环境前置条件"与附录 C, 动手前必读):
 *  1. start() 的 M→S 切换清单必须包含 PMP 配置(最简两行):
 *       w_pmpaddr0(0x3fffffffffffffull); w_pmpcfg0(0xf);
 *     否则在新版 QEMU 上 mret 进 S 态的第一条取指即触发 fault(全程无输出)。
 *  2. entry.S 里的陷阱向量标号前加 .balign 4(mtvec 要求 4 字节对齐,
 *     不满足时写入会被硬件静默丢弃)。
 */
#include "types.h"
#include "riscv.h"
#include "course_sid.h"
#include "console.h"
#include "printf.h"
#include "proc.h"
#include "kalloc.h"
#include "vmm.h"

void main(void) {
  // 执行顺序：初始化 UART、PLIC 和输入缓冲；输出学号及 mod97 横幅；输出 printf 零值测试；输出负值测试；输出最大 int 测试；输出空字符串测试；输出长字符串测试；初始化物理页位图；执行默认关闭的物理页和页表自测；建立内核页表；启用内核 Sv39 分页；如果启用 LAB3_VM_ONLY 则打印 satp 并停在 wfi；初始化进程表和调度器现场；初始化陷阱向量及设备和时钟中断来源；创建并装载首个用户 sh；进入调度器。
    consoleinit();

    // 输出 banner
    // LAB1_BANNER_PROTOCOL = 0: 明文 + 换行
    printf("OSLAB1 sid=%ld mod97=0x%x\n",
           COURSE_SID, COURSE_SID % 97);

    // printf 边界测试
    printf("test0=%d\n", 0);
    printf("testneg=%d\n", -1);
    printf("testmax=%d\n", 2147483647);
    printf("testempty=%s\n", "");
    printf("testlong=%s\n", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");

    kinit();
#ifdef LAB5_SELFTEST
    kref_selftest();
    cowfaultselftest();
#endif
    vmselftest();
    kvminit();
    kvminithart();
#ifdef LAB3_VM_ONLY
    printf("LAB3-SELFTEST kernel Sv39 PASS satp=0x%x\n", r_satp());
    for (;;) asm volatile("wfi");
#endif
    procinit();
    
    trapinit();
    virtio_disk_init();
    binit();
    iinit();
    fileinit();
    
    userinit();
  
    scheduler();
}
