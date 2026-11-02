.section .text
.globl swtch
swtch:
# 执行顺序：把旧 ra 保存到 a0 指向的 context；把旧 sp 保存到 a0 指向的 context；把旧 s0 保存到 a0 指向的 context；把旧 s1 保存到 a0 指向的 context；把旧 s2 保存到 a0 指向的 context；把旧 s3 保存到 a0 指向的 context；把旧 s4 保存到 a0 指向的 context；把旧 s5 保存到 a0 指向的 context；把旧 s6 保存到 a0 指向的 context；把旧 s7 保存到 a0 指向的 context；把旧 s8 保存到 a0 指向的 context；把旧 s9 保存到 a0 指向的 context；把旧 s10 保存到 a0 指向的 context；把旧 s11 保存到 a0 指向的 context；从 a1 指向的新 context 恢复 ra；从 a1 指向的新 context 恢复 sp；从 a1 指向的新 context 恢复 s0；从 a1 指向的新 context 恢复 s1；从 a1 指向的新 context 恢复 s2；从 a1 指向的新 context 恢复 s3；从 a1 指向的新 context 恢复 s4；从 a1 指向的新 context 恢复 s5；从 a1 指向的新 context 恢复 s6；从 a1 指向的新 context 恢复 s7；从 a1 指向的新 context 恢复 s8；从 a1 指向的新 context 恢复 s9；从 a1 指向的新 context 恢复 s10；从 a1 指向的新 context 恢复 s11；执行 ret 跳到新 ra，首次进入 usertrapret，恢复旧现场时返回原调用点。
# a0 为旧 context，a1 为新 context，偏移与 proc.h 一致。
# 保存返回地址、栈指针及调用约定要求保留的 s0-s11。
  sd ra, 0(a0)
  sd sp, 8(a0)
  sd s0, 16(a0)
  sd s1, 24(a0)
  sd s2, 32(a0)
  sd s3, 40(a0)
  sd s4, 48(a0)
  sd s5, 56(a0)
  sd s6, 64(a0)
  sd s7, 72(a0)
  sd s8, 80(a0)
  sd s9, 88(a0)
  sd s10, 96(a0)
  sd s11, 104(a0)
# 恢复另一个内核现场，恢复 sp 即切换内核栈。
  ld ra, 0(a1)
  ld sp, 8(a1)
  ld s0, 16(a1)
  ld s1, 24(a1)
  ld s2, 32(a1)
  ld s3, 40(a1)
  ld s4, 48(a1)
  ld s5, 56(a1)
  ld s6, 64(a1)
  ld s7, 72(a1)
  ld s8, 80(a1)
  ld s9, 88(a1)
  ld s10, 96(a1)
  ld s11, 104(a1)
# 使用刚恢复的 ra：首次跳到 usertrapret，恢复旧现场则继续原调用。
  ret
