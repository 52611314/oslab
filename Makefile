.DEFAULT_GOAL := kernel/kernel
# lab1 骨架 Makefile(课程提供;新增源文件时把它加进 OBJS)
CC   = riscv64-unknown-elf-gcc
LD   = riscv64-unknown-elf-ld
CFLAGS = -Wall -Werror -O -std=gnu99 -mcmodel=medany -ffreestanding \
         -nostdlib -fno-common -ggdb -march=rv64gc -fno-stack-protector -fno-pie
QEMU = qemu-system-riscv64

# 将 Lab2 进程、系统调用、陷阱入口、上下文切换和内嵌程序链接进内核。
OBJS = kernel/entry.o kernel/start.o kernel/console.o kernel/printf.o kernel/main.o \
       kernel/proc.o kernel/syscall.o kernel/trap.o kernel/kernelvec.o \
       kernel/swtch.o kernel/trampoline.o kernel/userimg.o kernel/kalloc.o kernel/vmm.o kernel/spinlock.o \
       kernel/virtio_disk.o kernel/kstring.o

# 临时验证默认关闭；配置变化通过 stamp 触发重编译，避免混用对象。
LAB4_LOST_WAKE ?= 0
CFLAGS += $(if $(filter 1,$(LAB4_LOST_WAKE)),-DLAB4_LOST_WAKE)
LAB4_RR ?= 0
CFLAGS += $(if $(filter 1,$(LAB4_RR)),-DLAB4_RR)
LAB3_SELFTEST ?= 0
LAB3_VM_ONLY ?= 0
LAB3_BOOT_SPIN ?= 0
CFLAGS += $(if $(filter 1,$(LAB3_SELFTEST)),-DLAB3_SELFTEST)
CFLAGS += $(if $(filter 1,$(LAB3_VM_ONLY)),-DLAB3_VM_ONLY)
CFLAGS += $(if $(filter 1,$(LAB3_BOOT_SPIN)),-DLAB3_BOOT_SPIN)
LAB5_SELFTEST ?= 0
CFLAGS += $(if $(filter 1,$(LAB5_SELFTEST)),-DLAB5_SELFTEST)

.PHONY: kernel qemu
kernel: kernel/kernel

kernel/kernel: $(OBJS) kernel/kernel.ld
	$(LD) -T kernel/kernel.ld -o $@ $(OBJS)

%.o: %.c kernel/riscv.h kernel/course_sid.h
	$(CC) $(CFLAGS) -Ikernel -c -o $@ $<

%.o: %.S
	$(CC) $(CFLAGS) -Ikernel -c -o $@ $<

# 复用课程构建规则；下方补全最终 UPROGS 的镜像依赖。
include Makefile.upgrade
UPROGS += badecall bufstorm badaccess memcap lab3check bench lottery_test stride_test alt priority_test lab4check
UPROGS += zerocopy cowpair echo cowtest vmtest
UPROGS += fsstress cat crashtest

.PHONY: FORCE
FORCE:
kernel/.lab3-config: FORCE
	@printf '%s\n' '$(CC) $(CFLAGS) $(UFLAGS) $(UPROGS)' > $@.tmp
	@cmp -s $@.tmp $@ && rm -f $@.tmp || mv $@.tmp $@
$(OBJS): kernel/.lab3-config
kernel/userimg.S: $(addprefix user-flat/,$(UPROGS:=.bin)) kernel/.lab3-config
user/usys.S: kernel/.lab3-config kernel/syscall.h
kernel/kalloc.o kernel/vmm.o: kernel/kalloc.h kernel/vmm.h kernel/memlayout.h
kernel/proc.o kernel/syscall.o kernel/trap.o kernel/console.o kernel/main.o: kernel/vmm.h kernel/kalloc.h kernel/memlayout.h

kernel/syscall.o kernel/console.o kernel/trap.o: kernel/console.h
kernel/proc.o: kernel/user_meta.h
kernel/proc.o kernel/syscall.o: kernel/param.h
kernel/proc.o kernel/syscall.o kernel/trap.o kernel/console.o kernel/main.o: kernel/proc.h kernel/lab2.h

# 官方 v2 跳板已具备 ax 属性和页对齐，使用标准虚拟 TRAPFRAME。
kernel/trampoline.o: kernel/trampoline.S kernel/memlayout.h kernel/riscv.h
	$(CC) $(CFLAGS) -Ikernel -c -o $@ $<

user-flat/user.lab3.ld: user/user.ld tools/user_meta.py
	mkdir -p user-flat
	python3 tools/user_meta.py --linker > $@.tmp
	mv $@.tmp $@

# 自有规则使用派生脚本；原 Makefile.upgrade 与内嵌表 ABI 保持原样。
# Makefile/脚本变化使旧 Bare 镜像重新链接；库对象按程序命名以支持并行构建。
$(addprefix user-flat/,$(UPROGS:=.bin)): user-flat/%.bin: user/%.c user/user.h user/ulib.c user/printf.c user/common.c user/common.h user/usys.S user-flat/user.lab3.ld Makefile tools/user_meta.py kernel/.lab3-config kernel/types.h kernel/syscall.h kernel/vm.h kernel/memlayout.h kernel/riscv.h
	$(CC) $(UFLAGS) -Iuser -c user/ulib.c -o user-flat/$*.ulib.o
	$(CC) $(UFLAGS) -Iuser -c user/printf.c -o user-flat/$*.printf.o
	$(CC) $(UFLAGS) -Iuser -c user/usys.S -o user-flat/$*.usys.o
	$(CC) $(UFLAGS) -Iuser -c $< -o user-flat/$*.o
	$(CC) $(UFLAGS) -Iuser -c user/common.c -o user-flat/$*.common.o
	$(LD) -T user-flat/user.lab3.ld -o user-flat/$*.elf user-flat/$*.o user-flat/$*.ulib.o user-flat/$*.printf.o user-flat/$*.usys.o user-flat/$*.common.o $(if $(filter sh,$*),--wrap=gets user-flat/sh_input.o)
	$(OBJCOPY) -O binary user-flat/$*.elf $@

user-flat/sh.bin: user-flat/sh_input.o
user-flat/cowtest.bin: kernel/param.h kernel/course_sid.h
user-flat/sh_input.o: user/sh_input.c user/user.h kernel/types.h user-flat/user.lab3.ld
	$(CC) $(UFLAGS) -c -o $@ $<

# 生成入口与内存大小表，写完临时文件再替换，避免半成品。
kernel/user_meta.h: tools/user_meta.py $(addprefix user-flat/,$(UPROGS:=.bin))
	python3 tools/user_meta.py $(UPROGS) > $@.tmp
	mv $@.tmp $@

HOSTCC ?= cc

QEMUOPTS_FS = -global virtio-mmio.force-legacy=false \
              -drive file=fs.img,if=none,format=raw,id=x0 \
              -device virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0
QEMU += $(QEMUOPTS_FS)

# 保留中间产物 user-flat/%.bin，防止先执行 make fs.img 时被 GNU Make 自动清理
.PRECIOUS: user-flat/%.bin

# 从 user-flat/%.elf 剥离调试段生成精简 ELF 可执行文件 user/_%（匹配 mkfs 的 "user/_name" 规则）
user/_%: user-flat/%.bin
	$(OBJCOPY) -S user-flat/$*.elf $@

mkfs/mkfs: mkfs/mkfs.c kernel/fs.h kernel/param.h kernel/types.h kernel/stat.h kernel/course_sid.h
	mkdir -p mkfs
	$(HOSTCC) -Wall -Werror -I. -o mkfs/mkfs mkfs/mkfs.c

fs.img: mkfs/mkfs $(patsubst %,user/_%,$(UPROGS))
	./mkfs/mkfs fs.img $(patsubst %,user/_%,$(UPROGS))

fsimg: fs.img

qemu: fs.img

# 验收环境固定(排雷环节禁止改动本行以下内容)
qemu: kernel/kernel
	$(QEMU) -machine virt -bios none -kernel kernel/kernel -nographic

clean:
	rm -f kernel/*.o kernel/kernel

$(OBJS): kernel/proc.h kernel/spinlock.h

$(OBJS): kernel/defs.h
kernel/virtio_disk.o: kernel/buf.h kernel/fs.h kernel/sleeplock.h kernel/virtio.h
