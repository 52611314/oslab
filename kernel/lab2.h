#ifndef LAB2_H
#define LAB2_H

/* 沿用 Lab2 的陷阱接口；Lab3 地址布局来自原始 memlayout.h。 */

// 汇编只使用地址常量，C 函数声明不能送入汇编器。
#ifndef __ASSEMBLER__
void trapinit(void);
void usertrap(void);
void usertrapret(void) __attribute__((noreturn));
void syscall(void);
#endif
#endif
