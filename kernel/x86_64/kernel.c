/* SPDX-License-Identifier: Apache-2.0 */
#include <stdint.h>
static inline void outb(uint16_t p,uint8_t v){__asm__ volatile("outb %0,%1"::"a"(v),"Nd"(p):"memory");}
static inline uint8_t inb(uint16_t p){uint8_t v;__asm__ volatile("inb %1,%0":"=a"(v):"Nd"(p):"memory");return v;}
static inline void qemu_debug_exit(uint8_t v){outb(0x00f4,v);}
static void serial_initialize(void){outb(0x3f9,0);outb(0x3fb,0x80);outb(0x3f8,3);outb(0x3f9,0);outb(0x3fb,3);outb(0x3fa,0xc7);outb(0x3fc,0x0b);}
static void serial_write_character(char c){for(uint32_t g=0;g<1000000u;++g)if((inb(0x3fd)&0x20u)!=0u){outb(0x3f8,(uint8_t)c);return;}}
static void serial_write_string(const char*s){while(*s){if(*s=='\n')serial_write_character('\r');serial_write_character(*s++);}}
__attribute__((noreturn)) void kernel_main(uint32_t mbi){serial_initialize();serial_write_string("MSM OS x86-64: kernel native aktif.\n");if(!mbi){serial_write_string("MSM_OS_X86_64_BOOT_FAIL: peta informasi boot kosong.\n");qemu_debug_exit(0x11);}else{serial_write_string("MSM_OS_X86_64_BOOT_OK\n");qemu_debug_exit(0x10);}for(;;)__asm__ volatile("cli; hlt");}
