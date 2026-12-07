.DEFAULT_GOAL := kernel
# lab1 骨架 Makefile(课程提供;新增源文件时把它加进 OBJS)
CC   = riscv64-unknown-elf-gcc
LD   = riscv64-unknown-elf-ld
CFLAGS = -Wall -Werror -O -std=gnu99 -mcmodel=medany -ffreestanding \
         -nostdlib -fno-common -ggdb -march=rv64gc -fno-stack-protector -fno-pie
QEMU = qemu-system-riscv64

# Kernel objects for the disk-backed system.
OBJS = kernel/entry.o kernel/start.o kernel/console.o kernel/printf.o kernel/main.o \
       kernel/proc.o kernel/syscall.o kernel/trap.o kernel/kernelvec.o \
       kernel/swtch.o kernel/trampoline.o kernel/kalloc.o kernel/vmm.o kernel/spinlock.o \
       kernel/virtio_disk.o kernel/kstring.o kernel/sleeplock.o kernel/bio.o kernel/log.o kernel/crash.o \
       kernel/fs.o kernel/file.o kernel/sysfile.o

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
LAB6_SELFTEST ?= 0
CFLAGS += $(if $(filter 1,$(LAB6_SELFTEST)),-DLAB6_SELFTEST)
LAB5_SELFTEST ?= 0
CFLAGS += $(if $(filter 1,$(LAB5_SELFTEST)),-DLAB5_SELFTEST)

.PHONY: kernel qemu
kernel: kernel/kernel fs.img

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
UPROGS += fsstress cat crashtest fstest

.PHONY: FORCE
FORCE:
kernel/.lab3-config: FORCE
	@printf '%s\n' '$(CC) $(CFLAGS)' > $@.tmp
	@cmp -s $@.tmp $@ && rm -f $@.tmp || mv $@.tmp $@
$(OBJS): kernel/.lab3-config
user/usys.S: kernel/syscall.h
kernel/kalloc.o kernel/vmm.o: kernel/kalloc.h kernel/vmm.h kernel/memlayout.h
kernel/proc.o kernel/syscall.o kernel/trap.o kernel/console.o kernel/main.o: kernel/vmm.h kernel/kalloc.h kernel/memlayout.h

kernel/syscall.o kernel/console.o kernel/trap.o: kernel/console.h
kernel/proc.o kernel/syscall.o: kernel/param.h
kernel/proc.o kernel/syscall.o kernel/trap.o kernel/console.o kernel/main.o: kernel/proc.h kernel/lab2.h

# 官方 v2 跳板已具备 ax 属性和页对齐，使用标准虚拟 TRAPFRAME。
kernel/trampoline.o: kernel/trampoline.S kernel/memlayout.h kernel/riscv.h
	$(CC) $(CFLAGS) -Ikernel -c -o $@ $<

user-flat/user.ld: user/user.ld tools/user_linker.py
	mkdir -p user-flat
	python3 tools/user_linker.py > $@.tmp
	mv $@.tmp $@

user-flat/.config: FORCE
	mkdir -p user-flat
	@printf '%s\n' '$(CC) $(LD) $(OBJCOPY) $(UFLAGS) $(UPROGS)' > $@.tmp
	@cmp -s $@.tmp $@ && rm -f $@.tmp || mv $@.tmp $@

# Use per-program objects so user programs can link in parallel.
$(addprefix user-flat/,$(UPROGS:=.elf)): user-flat/%.elf: user/%.c user/user.h user/ulib.c user/printf.c user/common.c user/common.h user/usys.S user-flat/user.ld Makefile tools/user_linker.py user-flat/.config kernel/types.h kernel/syscall.h kernel/vm.h kernel/memlayout.h kernel/riscv.h
	$(CC) $(UFLAGS) -Iuser -c user/ulib.c -o user-flat/$*.ulib.o
	$(CC) $(UFLAGS) -Iuser -c user/printf.c -o user-flat/$*.printf.o
	$(CC) $(UFLAGS) -Iuser -c user/usys.S -o user-flat/$*.usys.o
	$(CC) $(UFLAGS) -Iuser -c $< -o user-flat/$*.o
	$(CC) $(UFLAGS) -Iuser -c user/common.c -o user-flat/$*.common.o
	$(LD) -T user-flat/user.ld -o $@ user-flat/$*.o user-flat/$*.ulib.o user-flat/$*.printf.o user-flat/$*.usys.o user-flat/$*.common.o $(if $(filter sh,$*),--wrap=gets user-flat/sh_input.o)

user-flat/sh.elf: user-flat/sh_input.o
user-flat/cowtest.elf: kernel/param.h kernel/course_sid.h
user-flat/sh_input.o: user/sh_input.c user/user.h kernel/types.h user-flat/user.ld
	$(CC) $(UFLAGS) -c -o $@ $<

HOSTCC ?= cc

QEMUOPTS_FS = -global virtio-mmio.force-legacy=false \
              -drive file=fs.img,if=none,format=raw,id=x0 \
              -device virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0
QEMU += $(QEMUOPTS_FS)

user/_%: user-flat/%.elf
	$(OBJCOPY) -S $< $@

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
kernel/bio.o kernel/log.o kernel/virtio_disk.o: kernel/buf.h kernel/fs.h kernel/sleeplock.h kernel/virtio.h
kernel/log.o: kernel/log.h kernel/param.h
kernel/sleeplock.o: kernel/sleeplock.h

kernel/fs.o kernel/file.o kernel/sysfile.o kernel/proc.o: kernel/fs.h kernel/file.h kernel/sleeplock.h kernel/param.h
kernel/fs.o: kernel/buf.h kernel/vmm.h
kernel/file.o: kernel/log.h kernel/console.h
kernel/sysfile.o: kernel/fcntl.h
kernel/proc.o: kernel/elf.h kernel/stat.h
