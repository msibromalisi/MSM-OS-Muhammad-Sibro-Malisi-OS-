# SPDX-License-Identifier: Apache-2.0
BUILD_DIR := build
KERNEL_ELF := $(BUILD_DIR)/msm-kernel.elf
KERNEL_OBJECTS := $(BUILD_DIR)/entry.o $(BUILD_DIR)/kernel.o

CC ?= gcc
LD ?= ld
CFLAGS := -std=c11 -O2 -Wall -Wextra -Werror -ffreestanding -fno-stack-protector -fno-pic -fno-pie -fno-asynchronous-unwind-tables -fno-unwind-tables -m64 -mno-red-zone -mno-sse -mno-sse2 -mno-mmx -msoft-float -mgeneral-regs-only -march=x86-64 -mno-bmi -mno-bmi2 -mcmodel=small
ASFLAGS := -m64 -ffreestanding -fno-pic -fno-pie
LDFLAGS := -nostdlib -z max-page-size=0x1000 -T kernel/x86_64/linker.ld

.PHONY: all clean iso validate qemu

all: $(KERNEL_ELF)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/entry.o: kernel/x86_64/entry.S | $(BUILD_DIR)
	$(CC) $(ASFLAGS) -c $< -o $@

$(BUILD_DIR)/kernel.o: kernel/x86_64/kernel.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL_ELF): $(KERNEL_OBJECTS) kernel/x86_64/linker.ld
	$(LD) $(LDFLAGS) -o $@ $(KERNEL_OBJECTS)

iso: $(KERNEL_ELF)
	command -v grub-mkrescue >/dev/null
	command -v xorriso >/dev/null
	mkdir -p $(BUILD_DIR)/iso/boot/grub
	cp $(KERNEL_ELF) $(BUILD_DIR)/iso/boot/msm-kernel.elf
	cp boot/grub/grub.cfg $(BUILD_DIR)/iso/boot/grub/grub.cfg
	grub-mkrescue -o $(BUILD_DIR)/msm-os-x86_64.iso $(BUILD_DIR)/iso

validate: $(KERNEL_ELF)
	grub-file --is-x86-multiboot2 $(KERNEL_ELF)
	readelf -h $(KERNEL_ELF) | grep -q 'Advanced Micro Devices X86-64'
	readelf -l $(KERNEL_ELF)

qemu: iso
	bash scripts/uji-boot-qemu.sh

clean:
	rm -rf $(BUILD_DIR)
