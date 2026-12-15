/* SPDX-License-Identifier: Apache-2.0 */
#include <stdint.h>

#define MULTIBOOT2_BOOT_MAGIC 0x36d76289u
#define MULTIBOOT2_INFO_LIMIT 0x40000000u
#define MULTIBOOT2_TAG_END 0u
#define MULTIBOOT2_TAG_MEMORY_MAP 6u
#define MULTIBOOT2_MEMORY_AVAILABLE 1u

struct multiboot2_info {
    uint32_t total_size;
    uint32_t reserved;
};

struct multiboot2_tag {
    uint32_t type;
    uint32_t size;
};

struct multiboot2_memory_map_tag {
    uint32_t type;
    uint32_t size;
    uint32_t entry_size;
    uint32_t entry_version;
};

struct multiboot2_memory_map_entry {
    uint64_t base_address;
    uint64_t length;
    uint32_t type;
    uint32_t reserved;
};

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

/*
 * Validate the complete Multiboot2 information block before trusting tags.
 * The current bootstrap maps only physical addresses below 1 GiB, so reject
 * any information block outside that mapped window.
 */
static int multiboot2_memory_map_valid(uint32_t information_address)
{
    if (information_address < sizeof(struct multiboot2_info) ||
        information_address >= MULTIBOOT2_INFO_LIMIT) {
        return 0;
    }

    const struct multiboot2_info *info =
        (const struct multiboot2_info *)(uintptr_t)information_address;

    if (info->total_size < 16u ||
        info->total_size > MULTIBOOT2_INFO_LIMIT - information_address) {
        return 0;
    }

    const uint8_t *cursor = (const uint8_t *)info + 8u;
    const uint8_t *end = (const uint8_t *)info + info->total_size;
    uint32_t usable_entries = 0u;
    int memory_map_seen = 0;
    int end_tag_seen = 0;

    while ((uintptr_t)cursor + sizeof(struct multiboot2_tag) <= (uintptr_t)end) {
        const struct multiboot2_tag *tag =
            (const struct multiboot2_tag *)(const void *)cursor;
        const uintptr_t remaining = (uintptr_t)end - (uintptr_t)cursor;

        if (tag->size < sizeof(struct multiboot2_tag) ||
            tag->size > remaining) {
            return 0;
        }

        if (tag->type == MULTIBOOT2_TAG_END) {
            if (tag->size != 8u) {
                return 0;
            }
            end_tag_seen = 1;
            break;
        }

        if (tag->type == MULTIBOOT2_TAG_MEMORY_MAP) {
            if (memory_map_seen ||
                tag->size < sizeof(struct multiboot2_memory_map_tag)) {
                return 0;
            }

            const struct multiboot2_memory_map_tag *map =
                (const struct multiboot2_memory_map_tag *)(const void *)tag;
            const uint32_t minimum_entry_size =
                (uint32_t)sizeof(struct multiboot2_memory_map_entry);

            if (map->entry_size < minimum_entry_size ||
                (tag->size - sizeof(*map)) % map->entry_size != 0u) {
                return 0;
            }

            memory_map_seen = 1;
            const uint8_t *entry_bytes = cursor + sizeof(*map);
            const uint8_t *map_end = cursor + tag->size;

            while (entry_bytes < map_end) {
                const struct multiboot2_memory_map_entry *entry =
                    (const struct multiboot2_memory_map_entry *)(const void *)entry_bytes;

                if (entry->length > UINT64_MAX - entry->base_address) {
                    return 0;
                }

                if (entry->type == MULTIBOOT2_MEMORY_AVAILABLE &&
                    entry->length != 0u) {
                    ++usable_entries;
                }
                entry_bytes += map->entry_size;
            }
        }

        const uintptr_t aligned_size = ((uintptr_t)tag->size + 7u) & ~(uintptr_t)7u;
        if (aligned_size > remaining) {
            return 0;
        }
        cursor += aligned_size;
    }

    return end_tag_seen && memory_map_seen && usable_entries != 0u;
}

__attribute__((noreturn))
void kernel_main(uint32_t multiboot_information_address)
{
    serial_initialize();
    serial_write_string("MSM OS x86-64: kernel native aktif.\n");

    if (multiboot2_memory_map_valid(multiboot_information_address)) {
        serial_write_string("MSM_OS_X86_64_MEMORY_MAP_OK\n");
        serial_write_string("MSM_OS_X86_64_BOOT_OK\n");
        qemu_debug_exit(0x10u);
    }

    serial_write_string("MSM_OS_X86_64_MEMORY_MAP_FAIL\n");
    qemu_debug_exit(0x11u);

    for (;;) {
        __asm__ volatile ("cli; hlt");
    }
}
