/* SPDX-License-Identifier: Apache-2.0 */
/*
 * MSM OS x86-64 experimental bootstrap.
 * GRUB Multiboot2 enters in 32-bit protected mode. This trampoline builds
 * identity-mapped 4-level paging for the first GiB and enters long mode.
 */
.section .multiboot2, "a"
.balign 8
mb2_header_start:
    .long 0xe85250d6
    .long 0
    .long mb2_header_end - mb2_header_start
    .long -(0xe85250d6 + (mb2_header_end - mb2_header_start))
    /* Request the Multiboot2 memory map (tag type 1, information type 6). */
    .short 1
    .short 0
    .long 12
    .long 6
    .balign 8
    /* End tag. */
    .short 0
    .short 0
    .long 8
mb2_header_end:

.section .text.boot, "ax"
.code32
.global _start
.type _start, @function
_start:
    cli
    cld

    /* Keep the Multiboot2 information pointer before CPUID clobbers EBX. */
    movl %ebx, boot_info_pointer
    movl $boot_stack_top, %esp
    andl $-16, %esp

    /* Verify the Multiboot2 entry contract. */
    cmpl $0x36d76289, %eax
    jne boot_failure

    /* Verify CPU long-mode support. */
    movl $0x80000000, %eax
    cpuid
    cmpl $0x80000001, %eax
    jb boot_failure
    movl $0x80000001, %eax
    cpuid
    btl $29, %edx
    jnc boot_failure

    /* Identity-map physical addresses 0..1 GiB using 2 MiB pages. */
    movl $page_directory, %edi
    movl $0x83, %eax
    movl $512, %ecx
.Lfill_page_directory:
    movl %eax, (%edi)
    movl $0, 4(%edi)
    addl $0x200000, %eax
    addl $8, %edi
    loop .Lfill_page_directory

    movl $page_directory, %eax
    orl $0x03, %eax
    movl %eax, page_directory_pointer_table
    movl $page_directory_pointer_table, %eax
    orl $0x03, %eax
    movl %eax, page_map_level_4_table

    /* Enable PAE, EFER.LME, paging, and protected mode. */
    movl %cr4, %eax
    orl $0x20, %eax
    movl %eax, %cr4

    movl $0xc0000080, %ecx
    rdmsr
    orl $0x100, %eax
    wrmsr

    movl $page_map_level_4_table, %eax
    movl %eax, %cr3

    movl %cr0, %eax
    orl $0x80000001, %eax
    movl %eax, %cr0

    lgdt gdt64_pointer
    ljmp $0x08, $long_mode_start

boot_failure:
    movl $0x11, %eax
    movl $0xf4, %edx
    outl %eax, %dx
    cli
.Lboot_failure_halt:
    hlt
    jmp .Lboot_failure_halt

.code64
long_mode_start:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    xorw %ax, %ax
    movw %ax, %fs
    movw %ax, %gs

    movabsq $boot_stack_top, %rsp
    andq $-16, %rsp
    xorl %ebp, %ebp
    movl boot_info_pointer(%rip), %edi
    call kernel_main

.Lreturned_from_kernel:
    cli
    hlt
    jmp .Lreturned_from_kernel
.size _start, . - _start

.balign 8
gdt64:
    .quad 0x0000000000000000
    .quad 0x00af9a000000ffff /* 64-bit ring-0 code */
    .quad 0x00cf92000000ffff /* ring-0 data */
gdt64_end:
gdt64_pointer:
    .word gdt64_end - gdt64 - 1
    .long gdt64

.section .bss, "aw", @nobits
.balign 8
boot_info_pointer:
    .long 0

.balign 4096
.global page_map_level_4_table
page_map_level_4_table:
    .skip 4096
.balign 4096
page_directory_pointer_table:
    .skip 4096
.balign 4096
page_directory:
    .skip 4096

.balign 16
boot_stack_bottom:
    .skip 16384
boot_stack_top:

.section .note.GNU-stack, "", @progbits
