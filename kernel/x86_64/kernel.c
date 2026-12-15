/* SPDX-License-Identifier: Apache-2.0 */
#include <stdint.h>

static inline void outb(uint16_t port, uint8_t value)
{
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port) : "memory");
}

static inline void outl(uint16_t port, uint32_t value)
{
    __asm__ volatile ("outl %0, %1" : : "a"(value), "Nd"(port) : "memory");
}

static inline uint8_t inb(uint16_t port)
{
    uint8_t value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port) : "memory");
    return value;
}

static inline void qemu_debug_exit(uint32_t value)
{
    /* Match QEMU isa-debug-exit's conventional 32-bit I/O access width. */
    outl(0x00f4, value);
}

static void serial_initialize(void)
{
    outb(0x3f9, 0x00);
    outb(0x3fb, 0x80);
    outb(0x3f8, 0x03);
    outb(0x3f9, 0x00);
    outb(0x3fb, 0x03);
    outb(0x3fa, 0xc7);
    outb(0x3fc, 0x0b);
}

static void serial_write_character(char value)
{
    for (uint32_t guard = 0; guard < 1000000u; ++guard) {
        if ((inb(0x3fd) & 0x20u) != 0u) {
            outb(0x3f8, (uint8_t)value);
            return;
        }
    }
}

static void serial_write_string(const char *value)
{
    while (*value != '\0') {
        if (*value == '\n') {
            serial_write_character('\r');
        }
        serial_write_character(*value++);
    }
}

__attribute__((noreturn))
void kernel_main(uint32_t multiboot_information_address)
{
    serial_initialize();
    serial_write_string("MSM OS x86-64: kernel native aktif.\n");

    if (multiboot_information_address == 0u) {
        serial_write_string("MSM_OS_X86_64_BOOT_FAIL: peta informasi boot kosong.\n");
        qemu_debug_exit(0x11u);
    } else {
        serial_write_string("MSM_OS_X86_64_BOOT_OK\n");
        qemu_debug_exit(0x10u);
    }

    for (;;) {
        __asm__ volatile ("cli; hlt");
    }
}
