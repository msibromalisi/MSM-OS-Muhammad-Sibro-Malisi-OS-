/* SPDX-License-Identifier: Apache-2.0 */
#include <stdint.h>

#define MULTIBOOT2_BOOT_MAGIC 0x36d76289u
#define MULTIBOOT2_INFO_LIMIT 0x40000000u
#define MULTIBOOT2_TAG_END 0u
#define MULTIBOOT2_TAG_MODULE 3u
#define MULTIBOOT2_TAG_MEMORY_MAP 6u
#define MULTIBOOT2_MEMORY_AVAILABLE 1u

#define PAGE_SIZE 4096u
#define PAGE_SHIFT 12u
#define PHYSICAL_LIMIT 0x40000000ull
#define FIRST_ALLOCATABLE_ADDRESS 0x00100000ull
#define PHYSICAL_PAGE_COUNT ((uint32_t)(PHYSICAL_LIMIT / PAGE_SIZE))
#define BITMAP_BYTES (PHYSICAL_PAGE_COUNT / 8u)

struct multiboot2_info {
    uint32_t total_size;
    uint32_t reserved;
};

struct multiboot2_tag {
    uint32_t type;
    uint32_t size;
};

struct multiboot2_module_tag {
    uint32_t type;
    uint32_t size;
    uint32_t start;
    uint32_t end;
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

extern uint8_t __kernel_start[];
extern uint8_t __kernel_end[];

static uint8_t physical_page_bitmap[BITMAP_BYTES];
/* Reserved pages are never releasable through the allocator API. */
static uint8_t physical_page_owned_bitmap[BITMAP_BYTES];
/* Separate type registry: only pages created by the page-table allocator may be released through its API. */
static uint8_t page_table_page_bitmap[BITMAP_BYTES];
/* A child page may have one parent in the detached hierarchy API. */
static uint8_t page_table_page_referenced_bitmap[BITMAP_BYTES];
/* Exact detached parent identity: parent page index + 1 (zero means none). */
static uint32_t page_table_parent_page_plus_one[PHYSICAL_PAGE_COUNT];
/* Exact slot owned by the parent; meaningful only when parent_page_plus_one != 0. */
static uint16_t page_table_parent_slot[PHYSICAL_PAGE_COUNT];
/* Reference count for managed data frames installed by detached 4 KiB leaf transactions. */
static uint16_t physical_page_mapping_references[PHYSICAL_PAGE_COUNT];
static uint32_t physical_pages_available;
static uint32_t physical_pages_allocated;
static uint32_t physical_page_allocation_hint;

/*
 * The bootstrap uses four-level paging with 48-bit canonical virtual
 * addresses. Keep this independent from physical-memory limits.
 */
static int virtual_address_is_canonical(uint64_t address)
{
    const uint64_t upper = address >> 48u;
    const uint64_t sign = (address >> 47u) & 1u;
    return sign == 0u ? upper == 0u : upper == 0xffffu;
}

static int virtual_address_is_page_aligned(uint64_t address)
{
    return (address & ((uint64_t)PAGE_SIZE - 1u)) == 0u;
}

/*
 * Validate a non-empty byte range without overflow or crossing the 48-bit
 * canonical-address hole. This is a prerequisite for future map/unmap APIs.
 */
static int virtual_address_range_is_canonical(uint64_t address, uint64_t length)
{
    if (length == 0u || !virtual_address_is_canonical(address)) return 0;
    const uint64_t span = length - 1u;
    if (span > UINT64_MAX - address) return 0;
    const uint64_t last = address + span;
    if (!virtual_address_is_canonical(last)) return 0;
    return ((address >> 47u) & 1u) == ((last >> 47u) & 1u);
}

static int virtual_memory_address_validation_test(void)
{
    return virtual_address_is_canonical(0x0000000000000000ull) &&
           virtual_address_is_canonical(0x00007fffffffffffull) &&
           virtual_address_is_canonical(0xffff800000000000ull) &&
           virtual_address_is_canonical(0xffffffffffffffffull) &&
           !virtual_address_is_canonical(0x0000800000000000ull) &&
           !virtual_address_is_canonical(0xffff7fffffffffffull) &&
           virtual_address_is_page_aligned(0x0000000000001000ull) &&
           virtual_address_is_page_aligned(0xffff800000001000ull) &&
           !virtual_address_is_page_aligned(0x0000000000001001ull) &&
           virtual_address_range_is_canonical(0x00007fffffffffffull, 1u) &&
           virtual_address_range_is_canonical(0xffffffffffffffffull, 1u) &&
           virtual_address_range_is_canonical(0x0000000000001000ull, PAGE_SIZE) &&
           !virtual_address_range_is_canonical(0x0000000000001000ull, 0u) &&
           !virtual_address_range_is_canonical(0x00007ffffffffffeull, 3u) &&
           !virtual_address_range_is_canonical(0xffffffffffffffffull, 2u) &&
           !virtual_address_range_is_canonical(0x0000000000000000ull, UINT64_MAX);
}

/* Supported 4 KiB leaf-entry bits for the current x86-64 baseline. */
#define PAGE_ENTRY_PRESENT 0x001ull
#define PAGE_ENTRY_WRITABLE 0x002ull
#define PAGE_ENTRY_USER 0x004ull
#define PAGE_ENTRY_WRITE_THROUGH 0x008ull
#define PAGE_ENTRY_CACHE_DISABLE 0x010ull
#define PAGE_ENTRY_ACCESSED 0x020ull
#define PAGE_ENTRY_DIRTY 0x040ull
#define PAGE_ENTRY_GLOBAL 0x100ull
#define PAGE_ENTRY_ADDRESS_MASK 0x000ffffffffff000ull
#define PAGE_ENTRY_ALLOWED_FLAGS (PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER | PAGE_ENTRY_WRITE_THROUGH | PAGE_ENTRY_CACHE_DISABLE | PAGE_ENTRY_ACCESSED | PAGE_ENTRY_DIRTY | PAGE_ENTRY_GLOBAL)

/* Build a 4 KiB leaf entry without touching the active page tables. */
static int page_table_leaf_entry_build(uint64_t physical_address, uint64_t flags, uint64_t *entry_out)
{
    if (entry_out == (uint64_t *)0 || physical_address >= PHYSICAL_LIMIT ||
        (physical_address & ((uint64_t)PAGE_SIZE - 1u)) != 0u ||
        (flags & PAGE_ENTRY_PRESENT) == 0u ||
        (flags & ~PAGE_ENTRY_ALLOWED_FLAGS) != 0u) {
        return 0;
    }
    *entry_out = (physical_address & PAGE_ENTRY_ADDRESS_MASK) | flags;
    return 1;
}

static int page_table_leaf_entry_validation_test(void)
{
    uint64_t entry = 0xfeedfacefeedfaceull;
    if (!page_table_leaf_entry_build(0x00200000ull, PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE, &entry) || entry != 0x00200003ull) return 0;
    if (!page_table_leaf_entry_build(0x00300000ull, PAGE_ENTRY_PRESENT | PAGE_ENTRY_USER, &entry) || entry != 0x00300005ull) return 0;
    entry = 0xfeedfacefeedfaceull;
    if (page_table_leaf_entry_build(0x00200000ull, PAGE_ENTRY_WRITABLE, &entry) || entry != 0xfeedfacefeedfaceull) return 0;
    if (page_table_leaf_entry_build(0x00200001ull, PAGE_ENTRY_PRESENT, &entry)) return 0;
    if (page_table_leaf_entry_build(PHYSICAL_LIMIT, PAGE_ENTRY_PRESENT, &entry)) return 0;
    if (page_table_leaf_entry_build(0x00200000ull, PAGE_ENTRY_PRESENT | 0x080ull, &entry)) return 0;
    return !page_table_leaf_entry_build(0x00200000ull, PAGE_ENTRY_PRESENT, (uint64_t *)0);
}

/* Bootstrap exports the active, identity-mapped four-level root table. */
extern uint8_t page_map_level_4_table[];
#define PAGE_ENTRY_LARGE 0x080ull
#define PAGE_2M_MASK 0x000fffffffe00000ull
#define PAGE_1G_RESERVED_LOW_MASK 0x000000003fffe000ull
#define PAGE_2M_RESERVED_LOW_MASK 0x00000000001fe000ull
/* NX and bits 52-62 are unsupported until the CPU feature contract enables them. */
#define PAGE_ENTRY_UNSUPPORTED_HIGH_MASK 0xfff0000000000000ull

static int page_table_entry_high_bits_valid(uint64_t entry)
{
    return (entry & PAGE_ENTRY_UNSUPPORTED_HIGH_MASK) == 0u;
}


/*
 * Pure mapping preflight. This computes a validated request only; it does
 * not allocate pages, inspect ownership, or mutate any page-table entry.
 */
#define PAGE_MAPPING_SIZE_4K 4096ull
#define PAGE_MAPPING_SIZE_2M 0x200000ull

struct page_mapping_plan {
    uint64_t virtual_address;
    uint64_t physical_address;
    uint64_t length;
    uint64_t flags;
    uint64_t page_size;
};

static int page_mapping_preflight(uint64_t virtual_address,
                                  uint64_t physical_address,
                                  uint64_t length,
                                  uint64_t page_size,
                                  uint64_t flags,
                                  struct page_mapping_plan *plan_out)
{
    uint64_t allowed_flags;
    struct page_mapping_plan candidate;

    if (plan_out == (struct page_mapping_plan *)0) return 0;
    if (page_size != PAGE_MAPPING_SIZE_4K &&
        page_size != PAGE_MAPPING_SIZE_2M) return 0;
    if (length == 0u || (length % page_size) != 0u) return 0;
    if ((virtual_address & (page_size - 1u)) != 0u ||
        (physical_address & (page_size - 1u)) != 0u) return 0;
    if (!virtual_address_range_is_canonical(virtual_address, length)) return 0;
    if (physical_address >= PHYSICAL_LIMIT ||
        length > PHYSICAL_LIMIT - physical_address) return 0;

    allowed_flags = PAGE_ENTRY_ALLOWED_FLAGS;
    if (page_size == PAGE_MAPPING_SIZE_2M) allowed_flags |= PAGE_ENTRY_LARGE;
    if ((flags & PAGE_ENTRY_PRESENT) == 0u ||
        (flags & ~allowed_flags) != 0u ||
        (page_size == PAGE_MAPPING_SIZE_2M && (flags & PAGE_ENTRY_LARGE) == 0u) ||
        (page_size == PAGE_MAPPING_SIZE_4K && (flags & PAGE_ENTRY_LARGE) != 0u)) return 0;

    candidate.virtual_address = virtual_address;
    candidate.physical_address = physical_address;
    candidate.length = length;
    candidate.flags = flags;
    candidate.page_size = page_size;
    *plan_out = candidate;
    return 1;
}

static int page_mapping_preflight_validation_test(void)
{
    struct page_mapping_plan plan;
    const struct page_mapping_plan sentinel = {
        0x1111111111111111ull, 0x2222222222222222ull,
        0x3333333333333333ull, 0x4444444444444444ull,
        0x5555555555555555ull
    };

    plan = sentinel;
    if (!page_mapping_preflight(0x00400000ull, 0x02000000ull,
                                PAGE_MAPPING_SIZE_4K, PAGE_MAPPING_SIZE_4K,
                                PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE,
                                &plan) ||
        plan.virtual_address != 0x00400000ull ||
        plan.physical_address != 0x02000000ull ||
        plan.length != PAGE_MAPPING_SIZE_4K ||
        plan.page_size != PAGE_MAPPING_SIZE_4K) return 0;

    if (!page_mapping_preflight(0x00800000ull, 0x04000000ull,
                                PAGE_MAPPING_SIZE_2M, PAGE_MAPPING_SIZE_2M,
                                PAGE_ENTRY_PRESENT | PAGE_ENTRY_USER | PAGE_ENTRY_LARGE,
                                &plan) ||
        plan.flags != (PAGE_ENTRY_PRESENT | PAGE_ENTRY_USER | PAGE_ENTRY_LARGE))
        return 0;

    plan = sentinel;
    if (page_mapping_preflight(0x0000800000000000ull, 0x02000000ull,
                               PAGE_MAPPING_SIZE_4K, PAGE_MAPPING_SIZE_4K,
                               PAGE_ENTRY_PRESENT, &plan) ||
        plan.virtual_address != sentinel.virtual_address ||
        plan.physical_address != sentinel.physical_address) return 0;
    if (page_mapping_preflight(0x00007ffffffffff000ull, 0x02000000ull,
                               PAGE_SIZE * 2ull, PAGE_MAPPING_SIZE_4K,
                               PAGE_ENTRY_PRESENT, &plan)) return 0;
    if (page_mapping_preflight(0x00400001ull, 0x02000000ull,
                               PAGE_MAPPING_SIZE_4K, PAGE_MAPPING_SIZE_4K,
                               PAGE_ENTRY_PRESENT, &plan)) return 0;
    if (page_mapping_preflight(0x00400000ull, 0x02000001ull,
                               PAGE_MAPPING_SIZE_4K, PAGE_MAPPING_SIZE_4K,
                               PAGE_ENTRY_PRESENT, &plan)) return 0;
    if (page_mapping_preflight(0x00400000ull, 0x02000000ull, 0u,
                               PAGE_MAPPING_SIZE_4K, PAGE_ENTRY_PRESENT, &plan)) return 0;
    if (page_mapping_preflight(0x00400000ull, 0x02000000ull, 4097u,
                               PAGE_MAPPING_SIZE_4K, PAGE_ENTRY_PRESENT, &plan)) return 0;
    if (page_mapping_preflight(0x00400000ull, PHYSICAL_LIMIT - PAGE_SIZE,
                               PAGE_SIZE * 2ull, PAGE_MAPPING_SIZE_4K,
                               PAGE_ENTRY_PRESENT, &plan)) return 0;
    if (page_mapping_preflight(0x00400000ull, 0x02000000ull,
                               PAGE_MAPPING_SIZE_4K, 0x1000ull,
                               PAGE_ENTRY_PRESENT | (1ull << 63u), &plan)) return 0;
    if (page_mapping_preflight(0x00400000ull, 0x02000000ull,
                               PAGE_MAPPING_SIZE_4K, PAGE_MAPPING_SIZE_4K,
                               PAGE_ENTRY_PRESENT | PAGE_ENTRY_LARGE, &plan)) return 0;
    if (page_mapping_preflight(0x00400000ull, 0x02000000ull,
                               PAGE_MAPPING_SIZE_2M, PAGE_MAPPING_SIZE_2M,
                               PAGE_ENTRY_PRESENT, &plan)) return 0;
    return 1;
}

/*
 * Translate through the bootstrap's identity-mapped page-table pages.
 * Returns 1 for mapped, 0 for not-present, and -1 for invalid metadata.
 * This is read-only: it never allocates, edits, or invalidates page tables.
 */
static int page_table_translate_access_from_root(uint64_t root_physical,
                                                     uint64_t virtual_address,
                                                     uint64_t *physical_out,
                                                     uint64_t *effective_flags_out)
{
    if (physical_out == (uint64_t *)0 || !virtual_address_is_canonical(virtual_address)) return -1;
    if (root_physical < FIRST_ALLOCATABLE_ADDRESS || root_physical >= PHYSICAL_LIMIT ||
        !virtual_address_is_page_aligned(root_physical)) return -1;
    volatile uint64_t *pml4 = (volatile uint64_t *)(uintptr_t)root_physical;
    const uint32_t i4 = (uint32_t)((virtual_address >> 39u) & 0x1ffu);
    const uint32_t i3 = (uint32_t)((virtual_address >> 30u) & 0x1ffu);
    const uint32_t i2 = (uint32_t)((virtual_address >> 21u) & 0x1ffu);
    const uint32_t i1 = (uint32_t)((virtual_address >> 12u) & 0x1ffu);
    uint64_t effective_flags = PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER;
    const uint64_t pml4e = pml4[i4];
    if ((pml4e & PAGE_ENTRY_PRESENT) == 0u) return 0;
    if (!page_table_entry_high_bits_valid(pml4e)) return -1;
    effective_flags &= pml4e;
    if ((pml4e & PAGE_ENTRY_LARGE) != 0u) return -1;
    const uint64_t pdpt_physical = pml4e & PAGE_ENTRY_ADDRESS_MASK;
    if (pdpt_physical < FIRST_ALLOCATABLE_ADDRESS || pdpt_physical >= PHYSICAL_LIMIT) return -1;
    volatile uint64_t *pdpt = (volatile uint64_t *)(uintptr_t)pdpt_physical;
    const uint64_t pdpte = pdpt[i3];
    if ((pdpte & PAGE_ENTRY_PRESENT) == 0u) return 0;
    if (!page_table_entry_high_bits_valid(pdpte)) return -1;
    effective_flags &= pdpte;
    /* 1 GiB leaves are not emitted by this bootstrap; reject them explicitly. */
    if ((pdpte & PAGE_ENTRY_LARGE) != 0u) return -1;
    const uint64_t pd_physical = pdpte & PAGE_ENTRY_ADDRESS_MASK;
    if (pd_physical < FIRST_ALLOCATABLE_ADDRESS || pd_physical >= PHYSICAL_LIMIT) return -1;
    volatile uint64_t *pd = (volatile uint64_t *)(uintptr_t)pd_physical;
    const uint64_t pde = pd[i2];
    if ((pde & PAGE_ENTRY_PRESENT) == 0u) return 0;
    if (!page_table_entry_high_bits_valid(pde)) return -1;
    effective_flags &= pde;
    if ((pde & PAGE_ENTRY_LARGE) != 0u) {
        if ((pde & PAGE_2M_RESERVED_LOW_MASK) != 0u) return -1;
        const uint64_t translated = (pde & PAGE_2M_MASK) | (virtual_address & 0x1fffffull);
        if (translated >= PHYSICAL_LIMIT) return -1;
        *physical_out = translated;
        if (effective_flags_out != (uint64_t *)0)
            *effective_flags_out = PAGE_ENTRY_PRESENT | (effective_flags & (PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER));
        return 1;
    }
    const uint64_t pt_physical = pde & PAGE_ENTRY_ADDRESS_MASK;
    if (pt_physical < FIRST_ALLOCATABLE_ADDRESS || pt_physical >= PHYSICAL_LIMIT) return -1;
    volatile uint64_t *pt = (volatile uint64_t *)(uintptr_t)pt_physical;
    const uint64_t pte = pt[i1];
    if ((pte & PAGE_ENTRY_PRESENT) == 0u) return 0;
    if (!page_table_entry_high_bits_valid(pte)) return -1;
    effective_flags &= pte;
    const uint64_t translated = (pte & PAGE_ENTRY_ADDRESS_MASK) | (virtual_address & 0xfffull);
    if (translated >= PHYSICAL_LIMIT) return -1;
    *physical_out = translated;
    if (effective_flags_out != (uint64_t *)0)
        *effective_flags_out = PAGE_ENTRY_PRESENT | (effective_flags & (PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER));
    return 1;
}

/* Compatibility wrapper: translation only, with no permission result. */
static int page_table_translate_from_root(uint64_t root_physical,
                                          uint64_t virtual_address,
                                          uint64_t *physical_out)
{
    return page_table_translate_access_from_root(
        root_physical, virtual_address, physical_out, (uint64_t *)0);
}

/* Production wrapper: inspect the active bootstrap root without modifying it. */
static int page_table_translate(uint64_t virtual_address, uint64_t *physical_out)
{
    return page_table_translate_from_root(
        (uint64_t)(uintptr_t)page_map_level_4_table,
        virtual_address, physical_out);
}

static int page_table_walk_validation_test(void)
{
    uint64_t physical = 0xfeedfacefeedfaceull;
    const uint64_t probes[] = { 0x00100000ull, 0x001fffffull, 0x00200000ull, 0x003fffffull, 0x3fffffffull };
    for (uint32_t i = 0u; i < (uint32_t)(sizeof(probes) / sizeof(probes[0])); ++i) {
        physical = 0xfeedfacefeedfaceull;
        if (page_table_translate(probes[i], &physical) != 1 || physical != probes[i]) return 0;
    }
    physical = 0xfeedfacefeedfaceull;
    if (page_table_translate(0x40000000ull, &physical) != 0 || physical != 0xfeedfacefeedfaceull) return 0;
    if (page_table_translate(0x0000800000000000ull, &physical) != -1) return 0;
    if (page_table_translate(0x00100000ull, (uint64_t *)0) != -1) return 0;
    return 1;
}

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

static __attribute__((noreturn)) void qemu_debug_exit(uint32_t value)
{
    outl(0x00f4, value);
    for (;;) {
        __asm__ volatile ("cli; hlt");
    }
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



struct interrupt_frame {
    uint64_t instruction_pointer;
    uint64_t code_segment;
    uint64_t flags;
    uint64_t stack_pointer;
    uint64_t stack_segment;
};

struct idt_entry {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t ist;
    uint8_t type_attributes;
    uint16_t offset_middle;
    uint32_t offset_high;
    uint32_t reserved;
} __attribute__((packed));

struct idt_pointer {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

static struct idt_entry exception_idt[256] __attribute__((aligned(16)));

static void idt_set_gate(uint8_t vector, uintptr_t handler)
{
    struct idt_entry *entry = &exception_idt[vector];
    entry->offset_low = (uint16_t)(handler & 0xffffu);
    entry->selector = 0x08u;
    entry->ist = 0u;
    entry->type_attributes = 0x8eu;
    entry->offset_middle = (uint16_t)((handler >> 16u) & 0xffffu);
    entry->offset_high = (uint32_t)(handler >> 32u);
    entry->reserved = 0u;
}

static __attribute__((noreturn)) void exception_halt(uint32_t code)
{
    outl(0x00f4, code);
    for (;;) {
        __asm__ volatile ("cli; hlt");
    }
}

static __attribute__((interrupt))
void exception_invalid_opcode(struct interrupt_frame *frame)
{
    (void)frame;
    serial_write_string("MSM_OS_X86_64_EXCEPTION_UD_CAUGHT\n");
    exception_halt(0x23u);
}

static __attribute__((interrupt))
void exception_double_fault(struct interrupt_frame *frame, uint64_t error_code)
{
    (void)frame;
    (void)error_code;
    serial_write_string("MSM_OS_X86_64_EXCEPTION_DF\n");
    exception_halt(0x22u);
}

static __attribute__((interrupt))
void exception_general_protection(struct interrupt_frame *frame, uint64_t error_code)
{
    (void)frame;
    (void)error_code;
    serial_write_string("MSM_OS_X86_64_EXCEPTION_GP\n");
    exception_halt(0x21u);
}

static __attribute__((interrupt))
void exception_page_fault(struct interrupt_frame *frame, uint64_t error_code)
{
    (void)frame;
    (void)error_code;
    uint64_t fault_address;
    __asm__ volatile ("mov %%cr2, %0" : "=r"(fault_address));
    (void)fault_address;
    serial_write_string("MSM_OS_X86_64_EXCEPTION_PF\n");
    exception_halt(0x20u);
}

static void exception_idt_initialize(void)
{
    idt_set_gate(6u, (uintptr_t)exception_invalid_opcode);
    idt_set_gate(8u, (uintptr_t)exception_double_fault);
    idt_set_gate(13u, (uintptr_t)exception_general_protection);
    idt_set_gate(14u, (uintptr_t)exception_page_fault);

    const struct idt_pointer pointer = {
        .limit = (uint16_t)(sizeof(exception_idt) - 1u),
        .base = (uint64_t)(uintptr_t)exception_idt
    };
    __asm__ volatile ("lidt %0" : : "m"(pointer) : "memory");
}

static int multiboot2_information_valid(uint32_t information_address)
{
    if ((information_address & 7u) != 0u ||
        information_address < sizeof(struct multiboot2_info) ||
        information_address >= MULTIBOOT2_INFO_LIMIT) {
        return 0;
    }

    const struct multiboot2_info *info =
        (const struct multiboot2_info *)(uintptr_t)information_address;

    if (info->total_size < 16u ||
        (info->total_size & 7u) != 0u ||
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
            if (tag->size != 8u || remaining != 8u) {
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

        const uintptr_t aligned_size =
            ((uintptr_t)tag->size + 7u) & ~(uintptr_t)7u;
        if (aligned_size > remaining) {
            return 0;
        }
        cursor += aligned_size;
    }

    return end_tag_seen && memory_map_seen && usable_entries != 0u;
}

static int page_table_page_is_registered(uint32_t page_index)
{
    return (page_table_page_bitmap[page_index >> 3u] & (uint8_t)(1u << (page_index & 7u))) != 0u;
}

static void page_table_page_register(uint32_t page_index)
{
    page_table_page_bitmap[page_index >> 3u] |= (uint8_t)(1u << (page_index & 7u));
}

static void page_table_page_unregister(uint32_t page_index)
{
    page_table_page_bitmap[page_index >> 3u] &= (uint8_t)~(uint8_t)(1u << (page_index & 7u));
}

static int page_table_page_is_referenced(uint32_t page_index)
{
    return (page_table_page_referenced_bitmap[page_index >> 3u] & (uint8_t)(1u << (page_index & 7u))) != 0u;
}

static void page_table_page_set_referenced(uint32_t page_index)
{
    page_table_page_referenced_bitmap[page_index >> 3u] |= (uint8_t)(1u << (page_index & 7u));
}

static void page_table_page_clear_referenced(uint32_t page_index)
{
    page_table_page_referenced_bitmap[page_index >> 3u] &= (uint8_t)~(uint8_t)(1u << (page_index & 7u));
}

static int page_table_parent_relation_matches(uint32_t child_page,
                                              uint32_t parent_page,
                                              uint32_t slot)
{
    return page_table_parent_page_plus_one[child_page] == parent_page + 1u &&
           page_table_parent_slot[child_page] == (uint16_t)slot;
}

/* The fast reference bitmap and exact parent metadata must never disagree. */
static int page_table_parent_metadata_consistent(uint32_t page_index)
{
    return page_table_page_is_referenced(page_index) ==
           (page_table_parent_page_plus_one[page_index] != 0u);
}

static int page_is_owned(uint32_t page_index)
{
    return (physical_page_owned_bitmap[page_index >> 3u] & (uint8_t)(1u << (page_index & 7u))) != 0u;
}

static void mark_page_owned(uint32_t page_index)
{
    physical_page_owned_bitmap[page_index >> 3u] |= (uint8_t)(1u << (page_index & 7u));
}

static void clear_page_owned(uint32_t page_index)
{
    physical_page_owned_bitmap[page_index >> 3u] &= (uint8_t)~(uint8_t)(1u << (page_index & 7u));
}

static int page_is_allocated(uint32_t page_index)
{
    return (physical_page_bitmap[page_index >> 3u] &
            (uint8_t)(1u << (page_index & 7u))) != 0u;
}

static void mark_page_allocated(uint32_t page_index)
{
    const uint8_t mask = (uint8_t)(1u << (page_index & 7u));
    uint8_t *slot = &physical_page_bitmap[page_index >> 3u];

    if ((*slot & mask) == 0u) {
        *slot |= mask;
        if (physical_pages_available != 0u) {
            --physical_pages_available;
        }
    }
}

static void mark_page_available(uint32_t page_index)
{
    const uint8_t mask = (uint8_t)(1u << (page_index & 7u));
    uint8_t *slot = &physical_page_bitmap[page_index >> 3u];

    const uint8_t current = *slot;
    if ((current & mask) != 0u) {
        *slot = (uint8_t)(current & (uint8_t)~mask);
        ++physical_pages_available;
    }
}

/* Reserve every page touched by [start, end), including partial pages. */
static void reserve_physical_range(uint64_t start, uint64_t end)
{
    if (end <= start || start >= PHYSICAL_LIMIT) {
        return;
    }
    if (end > PHYSICAL_LIMIT) {
        end = PHYSICAL_LIMIT;
    }

    const uint64_t first_page = start >> PAGE_SHIFT;
    const uint64_t end_page = (end + PAGE_SIZE - 1u) >> PAGE_SHIFT;

    for (uint64_t page = first_page; page < end_page; ++page) {
        mark_page_allocated((uint32_t)page);
    }
}

/* Only complete pages inside usable RAM ranges become allocatable. */
static void expose_usable_physical_range(uint64_t start, uint64_t end)
{
    if (end <= FIRST_ALLOCATABLE_ADDRESS ||
        start >= PHYSICAL_LIMIT) {
        return;
    }
    if (start < FIRST_ALLOCATABLE_ADDRESS) {
        start = FIRST_ALLOCATABLE_ADDRESS;
    }
    if (end > PHYSICAL_LIMIT) {
        end = PHYSICAL_LIMIT;
    }

    start = (start + PAGE_SIZE - 1u) & ~((uint64_t)PAGE_SIZE - 1u);
    end &= ~((uint64_t)PAGE_SIZE - 1u);

    const uint32_t first_page = (uint32_t)(start >> PAGE_SHIFT);
    const uint32_t end_page = (uint32_t)(end >> PAGE_SHIFT);
    if (first_page >= PHYSICAL_PAGE_COUNT ||
        end_page > PHYSICAL_PAGE_COUNT ||
        end_page < first_page) {
        serial_write_string("MSM_OS_X86_64_PMM_EXPOSE_BOUNDS_FAIL\n");
        qemu_debug_exit(0x11u);
    }

    for (uint32_t page_index = first_page;
         page_index < end_page;
         ++page_index) {
        if (page_index >= PHYSICAL_PAGE_COUNT) {
            serial_write_string("MSM_OS_X86_64_PMM_EXPOSE_INDEX_FAIL\n");
            qemu_debug_exit(0x11u);
        }
        mark_page_available(page_index);
    }
}

static const struct multiboot2_memory_map_tag *
find_memory_map(const struct multiboot2_info *info)
{
    const uint8_t *cursor = (const uint8_t *)info + 8u;
    const uint8_t *end = (const uint8_t *)info + info->total_size;

    while (cursor + sizeof(struct multiboot2_tag) <= end) {
        const struct multiboot2_tag *tag =
            (const struct multiboot2_tag *)(const void *)cursor;
        if (tag->type == MULTIBOOT2_TAG_END) {
            return (const struct multiboot2_memory_map_tag *)0;
        }
        if (tag->type == MULTIBOOT2_TAG_MEMORY_MAP) {
            return (const struct multiboot2_memory_map_tag *)(const void *)tag;
        }
        cursor += ((uintptr_t)tag->size + 7u) & ~(uintptr_t)7u;
    }
    return (const struct multiboot2_memory_map_tag *)0;
}

static void physical_memory_initialize(uint32_t information_address)
{
    for (uint32_t i = 0u; i < BITMAP_BYTES; ++i) {
        physical_page_bitmap[i] = 0xffu;
        physical_page_owned_bitmap[i] = 0u;
        page_table_page_bitmap[i] = 0u;
        page_table_page_referenced_bitmap[i] = 0u;
    }
    for (uint32_t page = 0u; page < PHYSICAL_PAGE_COUNT; ++page) {
        page_table_parent_page_plus_one[page] = 0u;
        page_table_parent_slot[page] = 0u;
    }
    physical_pages_available = 0u;
    physical_pages_allocated = 0u;
    physical_page_allocation_hint =
        (uint32_t)(FIRST_ALLOCATABLE_ADDRESS >> PAGE_SHIFT);
    serial_write_string("MSM_OS_X86_64_PMM_BITMAP_READY\n");

    const struct multiboot2_info *info =
        (const struct multiboot2_info *)(uintptr_t)information_address;
    const struct multiboot2_memory_map_tag *map = find_memory_map(info);
    if (map == (const struct multiboot2_memory_map_tag *)0) {
        qemu_debug_exit(0x11u);
    }

    const uint32_t map_size = map->size;
    const uint32_t entry_size = map->entry_size;

    if (map_size < sizeof(*map) ||
        entry_size < sizeof(struct multiboot2_memory_map_entry) ||
        (map_size - sizeof(*map)) % entry_size != 0u ||
        map_size > info->total_size) {
        serial_write_string("MSM_OS_X86_64_PMM_MAP_INVALID\n");
        qemu_debug_exit(0x11u);
    }

    const uint8_t *entry_bytes = (const uint8_t *)map + sizeof(*map);
    const uint8_t *map_end = (const uint8_t *)map + map_size;
    while (entry_bytes < map_end) {
        const struct multiboot2_memory_map_entry *entry =
            (const struct multiboot2_memory_map_entry *)(const void *)entry_bytes;
        const uint64_t base = entry->base_address;
        const uint64_t length = entry->length;
        const uint32_t type = entry->type;

        if (type == MULTIBOOT2_MEMORY_AVAILABLE && length != 0u) {
            if (length > UINT64_MAX - base) {
                serial_write_string("MSM_OS_X86_64_PMM_RANGE_OVERFLOW\n");
                qemu_debug_exit(0x11u);
            }
            expose_usable_physical_range(base, base + length);
        }
        entry_bytes += entry_size;
    }

    serial_write_string("MSM_OS_X86_64_PMM_USABLE_RANGES_READY\n");

    /* Low memory, the loaded kernel/BSS, and Multiboot2 data are never free. */
    reserve_physical_range(0u, FIRST_ALLOCATABLE_ADDRESS);
    reserve_physical_range((uint64_t)(uintptr_t)__kernel_start,
                           (uint64_t)(uintptr_t)__kernel_end);
    reserve_physical_range(information_address,
                           (uint64_t)information_address + info->total_size);
    serial_write_string("MSM_OS_X86_64_PMM_CORE_RESERVED\n");

    /* GRUB-loaded modules remain reserved until a module manager exists. */
    const uint8_t *cursor = (const uint8_t *)info + 8u;
    const uint8_t *end = (const uint8_t *)info + info->total_size;
    while (cursor + sizeof(struct multiboot2_tag) <= end) {
        const struct multiboot2_tag *tag =
            (const struct multiboot2_tag *)(const void *)cursor;
        if (tag->type == MULTIBOOT2_TAG_END) {
            break;
        }
        if (tag->type == MULTIBOOT2_TAG_MODULE &&
            tag->size >= sizeof(struct multiboot2_module_tag)) {
            const struct multiboot2_module_tag *module =
                (const struct multiboot2_module_tag *)(const void *)tag;
            if (module->end >= module->start) {
                reserve_physical_range(module->start, module->end);
            }
        }
        cursor += ((uintptr_t)tag->size + 7u) & ~(uintptr_t)7u;
    }
    serial_write_string("MSM_OS_X86_64_PMM_INIT_DONE\n");
}

/*
 * Recount free bitmap entries and verify allocator metadata.
 * This is intentionally a diagnostic scan: it runs during the boot smoke test,
 * not on the allocation fast path.
 */
static int physical_memory_accounting_valid(void)
{
    uint32_t free_pages = 0u;

    for (uint32_t page = 0u; page < PHYSICAL_PAGE_COUNT; ++page) {
        const uint16_t mapping_references = physical_page_mapping_references[page];
        if (mapping_references != 0u &&
            (!page_is_allocated(page) || !page_is_owned(page) ||
             page_table_page_is_registered(page))) {
            return 0;
        }
        if (!page_is_allocated(page)) {
            if (page < (uint32_t)(FIRST_ALLOCATABLE_ADDRESS >> PAGE_SHIFT)) {
                return 0;
            }
            ++free_pages;
        }
    }

    const uint32_t first_allocatable_page =
        (uint32_t)(FIRST_ALLOCATABLE_ADDRESS >> PAGE_SHIFT);

    return free_pages == physical_pages_available &&
           physical_page_allocation_hint >= first_allocatable_page &&
           physical_page_allocation_hint < PHYSICAL_PAGE_COUNT;
}

/*
 * Find a free page in [first_page, end_page). The caller supplies a bounded
 * range; PHYSICAL_PAGE_COUNT is also used as the not-found sentinel.
 */
static uint32_t physical_page_find_free(uint32_t first_page,
                                        uint32_t end_page)
{
    for (uint32_t page = first_page; page < end_page; ++page) {
        if (!page_is_allocated(page)) {
            return page;
        }
    }
    return PHYSICAL_PAGE_COUNT;
}

/*
 * Allocate from a rotating search hint. This avoids rescanning all earlier
 * allocations on every call while retaining a wraparound path for holes.
 */
static uint64_t physical_page_allocate(void)
{
    const uint32_t first_allocatable_page =
        (uint32_t)(FIRST_ALLOCATABLE_ADDRESS >> PAGE_SHIFT);

    if (physical_pages_available == 0u) {
        return 0u;
    }

    uint32_t start_page = physical_page_allocation_hint;
    if (start_page < first_allocatable_page ||
        start_page >= PHYSICAL_PAGE_COUNT) {
        start_page = first_allocatable_page;
    }

    uint32_t page = physical_page_find_free(start_page,
                                            PHYSICAL_PAGE_COUNT);
    if (page == PHYSICAL_PAGE_COUNT && start_page > first_allocatable_page) {
        page = physical_page_find_free(first_allocatable_page, start_page);
    }
    if (page == PHYSICAL_PAGE_COUNT) {
        /* The availability counter and bitmap disagree; fail closed. */
        physical_pages_available = 0u;
        return 0u;
    }

    mark_page_allocated(page);
    mark_page_owned(page);
    ++physical_pages_allocated;

    physical_page_allocation_hint = page + 1u;
    if (physical_page_allocation_hint >= PHYSICAL_PAGE_COUNT) {
        physical_page_allocation_hint = first_allocatable_page;
    }

    return (uint64_t)page << PAGE_SHIFT;
}

/*
 * Release an allocator-owned page. Generic callers may release data pages,
 * while the page-table allocator uses the explicit allow_page_table path.
 */
static int physical_page_free_internal(uint64_t physical_address, int allow_page_table)
{
    if (physical_address < FIRST_ALLOCATABLE_ADDRESS || physical_address >= PHYSICAL_LIMIT ||
        (physical_address & ((uint64_t)PAGE_SIZE - 1u)) != 0u) return 0;
    const uint32_t page = (uint32_t)(physical_address >> PAGE_SHIFT);
    if (page >= PHYSICAL_PAGE_COUNT ||
        (!allow_page_table && page_table_page_is_registered(page)) ||
        physical_page_mapping_references[page] != 0u ||
        !page_is_owned(page) || !page_is_allocated(page) || physical_pages_allocated == 0u) return 0;
    clear_page_owned(page);
    mark_page_available(page);
    --physical_pages_allocated;
    if (page < physical_page_allocation_hint) physical_page_allocation_hint = page;
    return 1;
}

/* Public PMM release must never bypass the page-table allocator lifecycle. */
static int physical_page_free(uint64_t physical_address)
{
    return physical_page_free_internal(physical_address, 0);
}


/*
 * Allocate one zeroed page for future paging structures. The bootstrap
 * identity-maps the managed physical window, so this pointer is usable
 * without changing CR3 or the active page tables.
 */
static uint64_t page_table_page_allocate(void)
{
    const uint64_t physical = physical_page_allocate();
    if (physical == 0u || physical >= PHYSICAL_LIMIT ||
        (physical & ((uint64_t)PAGE_SIZE - 1u)) != 0u) {
        if (physical != 0u) (void)physical_page_free(physical);
        return 0u;
    }

    volatile uint64_t *entries = (volatile uint64_t *)(uintptr_t)physical;
    for (uint32_t i = 0u; i < 512u; ++i) entries[i] = 0u;
    page_table_page_register((uint32_t)(physical >> PAGE_SHIFT));
    return physical;
}

/* Zero before release so stale paging entries cannot be reused accidentally. */
static int page_table_page_release(uint64_t physical)
{
    if (physical < FIRST_ALLOCATABLE_ADDRESS || physical >= PHYSICAL_LIMIT ||
        (physical & ((uint64_t)PAGE_SIZE - 1u)) != 0u) return 0;

    const uint32_t page = (uint32_t)(physical >> PAGE_SHIFT);
    if (page >= PHYSICAL_PAGE_COUNT || !page_table_page_is_registered(page) ||
        !page_table_parent_metadata_consistent(page) ||
        page_table_page_is_referenced(page) || !page_is_owned(page) ||
        !page_is_allocated(page) || physical_pages_allocated == 0u) return 0;

    volatile uint64_t *entries = (volatile uint64_t *)(uintptr_t)physical;
    /* Never free a table that still contains present or stale child entries. */
    for (uint32_t i = 0u; i < 512u; ++i) {
        if (entries[i] != 0u) return 0;
    }
    if (!physical_page_free_internal(physical, 1)) return 0;
    page_table_page_unregister(page);
    return 1;
}

/*
 * Link a registered child into an unattached page-table parent. This API
 * deliberately does not modify the active root, CR3, or TLB.
 * A child may have only one parent in this experimental detached hierarchy.
 */
static int page_table_detached_link_child(uint64_t parent_physical,
                                          uint32_t index,
                                          uint64_t child_physical,
                                          uint64_t flags)
{
    if (parent_physical < FIRST_ALLOCATABLE_ADDRESS ||
        parent_physical >= PHYSICAL_LIMIT ||
        child_physical < FIRST_ALLOCATABLE_ADDRESS ||
        child_physical >= PHYSICAL_LIMIT ||
        (parent_physical & ((uint64_t)PAGE_SIZE - 1u)) != 0u ||
        (child_physical & ((uint64_t)PAGE_SIZE - 1u)) != 0u ||
        index >= 512u || parent_physical == child_physical ||
        (flags & PAGE_ENTRY_PRESENT) == 0u ||
        (flags & ~((uint64_t)(PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER |
                              PAGE_ENTRY_WRITE_THROUGH | PAGE_ENTRY_CACHE_DISABLE))) != 0u)
        return 0;

    const uint32_t parent_page = (uint32_t)(parent_physical >> PAGE_SHIFT);
    const uint32_t child_page = (uint32_t)(child_physical >> PAGE_SHIFT);
    if (!page_table_page_is_registered(parent_page) ||
        !page_table_page_is_registered(child_page) ||
        !page_table_parent_metadata_consistent(parent_page) ||
        !page_table_parent_metadata_consistent(child_page) ||
        page_table_page_is_referenced(child_page) ||
        !page_is_owned(parent_page) || !page_is_allocated(parent_page) ||
        !page_is_owned(child_page) || !page_is_allocated(child_page))
        return 0;

    /*
     * Walk the proposed parent's ancestry. Reject a cycle and fail closed if
     * any recorded edge is stale, malformed, or no longer points at its child.
     */
    uint32_t ancestor_page = parent_page;
    for (uint32_t depth = 0u; depth < PHYSICAL_PAGE_COUNT; ++depth) {
        if (ancestor_page == child_page) return 0;
        if (!page_table_parent_metadata_consistent(ancestor_page)) return 0;
        const uint32_t ancestor_parent_plus_one =
            page_table_parent_page_plus_one[ancestor_page];
        if (ancestor_parent_plus_one == 0u) break;

        const uint32_t recorded_parent = ancestor_parent_plus_one - 1u;
        const uint32_t recorded_slot = page_table_parent_slot[ancestor_page];
        if (recorded_parent >= PHYSICAL_PAGE_COUNT || recorded_slot >= 512u ||
            !page_table_page_is_registered(recorded_parent) ||
            !page_is_owned(recorded_parent) || !page_is_allocated(recorded_parent))
            return 0;

        const uint64_t recorded_parent_physical =
            (uint64_t)recorded_parent << PAGE_SHIFT;
        volatile uint64_t *recorded_parent_table =
            (volatile uint64_t *)(uintptr_t)recorded_parent_physical;
        const uint64_t recorded_entry = recorded_parent_table[recorded_slot];
        const uint64_t ancestor_physical = (uint64_t)ancestor_page << PAGE_SHIFT;
        if ((recorded_entry & PAGE_ENTRY_PRESENT) == 0u ||
            (recorded_entry & PAGE_ENTRY_ADDRESS_MASK) != ancestor_physical)
            return 0;
        ancestor_page = recorded_parent;
        if (depth + 1u == PHYSICAL_PAGE_COUNT) return 0;
    }

    volatile uint64_t *parent = (volatile uint64_t *)(uintptr_t)parent_physical;
    if (parent[index] != 0u) return 0;
    parent[index] = (child_physical & PAGE_ENTRY_ADDRESS_MASK) | flags;
    page_table_parent_page_plus_one[child_page] = parent_page + 1u;
    page_table_parent_slot[child_page] = (uint16_t)index;
    page_table_page_set_referenced(child_page);
    return 1;
}

/* Detach a child from its registered parent before the child can be released. */
static int page_table_detached_unlink_child(uint64_t parent_physical,
                                            uint32_t index,
                                            uint64_t child_physical)
{
    if (parent_physical < FIRST_ALLOCATABLE_ADDRESS ||
        parent_physical >= PHYSICAL_LIMIT ||
        child_physical < FIRST_ALLOCATABLE_ADDRESS ||
        child_physical >= PHYSICAL_LIMIT ||
        (parent_physical & ((uint64_t)PAGE_SIZE - 1u)) != 0u ||
        (child_physical & ((uint64_t)PAGE_SIZE - 1u)) != 0u ||
        index >= 512u || parent_physical == child_physical)
        return 0;

    const uint32_t parent_page = (uint32_t)(parent_physical >> PAGE_SHIFT);
    const uint32_t child_page = (uint32_t)(child_physical >> PAGE_SHIFT);
    if (!page_table_page_is_registered(parent_page) ||
        !page_table_page_is_registered(child_page) ||
        !page_table_parent_metadata_consistent(parent_page) ||
        !page_table_parent_metadata_consistent(child_page) ||
        !page_table_page_is_referenced(child_page) ||
        !page_table_parent_relation_matches(child_page, parent_page, index) ||
        !page_is_owned(parent_page) || !page_is_allocated(parent_page) ||
        !page_is_owned(child_page) || !page_is_allocated(child_page))
        return 0;

    volatile uint64_t *parent = (volatile uint64_t *)(uintptr_t)parent_physical;
    const uint64_t entry = parent[index];
    if ((entry & PAGE_ENTRY_PRESENT) == 0u ||
        (entry & PAGE_ENTRY_ADDRESS_MASK) != child_physical)
        return 0;

    /* Never orphan a subtree: a child must be empty before detaching it. */
    volatile uint64_t *child = (volatile uint64_t *)(uintptr_t)child_physical;
    for (uint32_t child_index = 0u; child_index < 512u; ++child_index) {
        if (child[child_index] != 0u) return 0;
    }

    parent[index] = 0u;
    page_table_parent_page_plus_one[child_page] = 0u;
    page_table_parent_slot[child_page] = 0u;
    page_table_page_clear_referenced(child_page);
    return 1;
}


/*
 * Bounded allocation journal for detached page-table preparation.
 * This first version records table allocations only; it deliberately does
 * not attach anything to an active root or perform CR3/TLB operations.
 */
#define PAGE_TABLE_TXN_MAX_ALLOCATIONS 4u
#define PAGE_TABLE_TXN_MAX_LINKS 4u
#define PAGE_TABLE_TXN_MAX_LEAVES 4u
#define PAGE_TABLE_TXN_MAX_SPLITS 2u
#define PAGE_ENTRY_PAT_LARGE 0x1000ull
#define PAGE_SPLIT_LEAF_FLAGS (PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER | PAGE_ENTRY_WRITE_THROUGH | PAGE_ENTRY_CACHE_DISABLE | PAGE_ENTRY_ACCESSED | PAGE_ENTRY_DIRTY | PAGE_ENTRY_GLOBAL)
struct page_table_transaction_link { uint64_t parent_physical; uint64_t child_physical; uint32_t slot; };
struct page_table_transaction_leaf { uint64_t table_physical; uint64_t expected_entry; uint64_t frame_physical; uint32_t slot; };
struct page_table_transaction_split {
    uint64_t parent_physical;
    uint64_t child_physical;
    uint64_t original_large_entry;
    uint64_t physical_base;
    uint64_t leaf_flags;
    uint32_t slot;
};
struct page_table_transaction {
    uint32_t allocation_count, allocation_capacity;
    uint32_t link_count, link_capacity;
    uint32_t leaf_count, leaf_capacity;
    uint32_t split_count, split_capacity;
    uint64_t allocations[PAGE_TABLE_TXN_MAX_ALLOCATIONS];
    struct page_table_transaction_link links[PAGE_TABLE_TXN_MAX_LINKS];
    struct page_table_transaction_leaf leaves[PAGE_TABLE_TXN_MAX_LEAVES];
    struct page_table_transaction_split splits[PAGE_TABLE_TXN_MAX_SPLITS];
};

static void page_table_transaction_initialize(struct page_table_transaction *txn, uint32_t capacity)
{
    if (txn == (struct page_table_transaction *)0) return;
    txn->allocation_count=0u; txn->allocation_capacity=capacity<=PAGE_TABLE_TXN_MAX_ALLOCATIONS?capacity:PAGE_TABLE_TXN_MAX_ALLOCATIONS;
    txn->link_count=0u; txn->link_capacity=capacity<=PAGE_TABLE_TXN_MAX_LINKS?capacity:PAGE_TABLE_TXN_MAX_LINKS;
    txn->leaf_count=0u; txn->leaf_capacity=capacity<=PAGE_TABLE_TXN_MAX_LEAVES?capacity:PAGE_TABLE_TXN_MAX_LEAVES;
    txn->split_count=0u; txn->split_capacity=capacity<=PAGE_TABLE_TXN_MAX_SPLITS?capacity:PAGE_TABLE_TXN_MAX_SPLITS;
    for(uint32_t i=0u;i<PAGE_TABLE_TXN_MAX_ALLOCATIONS;++i) txn->allocations[i]=0u;
    for(uint32_t i=0u;i<PAGE_TABLE_TXN_MAX_LINKS;++i){txn->links[i].parent_physical=0u;txn->links[i].child_physical=0u;txn->links[i].slot=0u;}
    for(uint32_t i=0u;i<PAGE_TABLE_TXN_MAX_LEAVES;++i){txn->leaves[i].table_physical=0u;txn->leaves[i].expected_entry=0u;txn->leaves[i].frame_physical=0u;txn->leaves[i].slot=0u;}
    for(uint32_t i=0u;i<PAGE_TABLE_TXN_MAX_SPLITS;++i){txn->splits[i].parent_physical=0u;txn->splits[i].child_physical=0u;txn->splits[i].original_large_entry=0u;txn->splits[i].physical_base=0u;txn->splits[i].leaf_flags=0u;txn->splits[i].slot=0u;}
}

static int page_table_transaction_contains_allocation(const struct page_table_transaction *txn,uint64_t physical)
{
    if(txn==(const struct page_table_transaction *)0 || txn->allocation_count>txn->allocation_capacity || txn->allocation_capacity>PAGE_TABLE_TXN_MAX_ALLOCATIONS) return 0;
    for(uint32_t i=0u;i<txn->allocation_count;++i) if(txn->allocations[i]==physical) return 1;
    return 0;
}

static uint64_t page_table_transaction_allocate(struct page_table_transaction *txn)
{
    if(txn==(struct page_table_transaction *)0 || txn->allocation_count>=txn->allocation_capacity || txn->allocation_count>=PAGE_TABLE_TXN_MAX_ALLOCATIONS) return 0u;
    const uint64_t physical=page_table_page_allocate(); if(physical==0u)return 0u;
    txn->allocations[txn->allocation_count++]=physical; return physical;
}

static int page_table_transaction_link_child(struct page_table_transaction *txn,uint64_t parent_physical,uint32_t slot,uint64_t child_physical,uint64_t flags)
{
    if(txn==(struct page_table_transaction *)0 || txn->link_count>=txn->link_capacity || txn->link_count>=PAGE_TABLE_TXN_MAX_LINKS ||
       !page_table_transaction_contains_allocation(txn,parent_physical) || !page_table_transaction_contains_allocation(txn,child_physical)) return 0;
    if(!page_table_detached_link_child(parent_physical,slot,child_physical,flags))return 0;
    struct page_table_transaction_link *link=&txn->links[txn->link_count++];
    link->parent_physical=parent_physical;link->child_physical=child_physical;link->slot=slot;return 1;
}

static int page_table_transaction_map_leaf(struct page_table_transaction *txn,uint64_t table_physical,uint32_t slot,uint64_t frame_physical,uint64_t flags)
{
    if(txn==(struct page_table_transaction *)0 || txn->leaf_count>=txn->leaf_capacity || txn->leaf_count>=PAGE_TABLE_TXN_MAX_LEAVES ||
       slot>=512u || !page_table_transaction_contains_allocation(txn,table_physical)) return 0;
    uint64_t entry=0u;
    if(frame_physical<FIRST_ALLOCATABLE_ADDRESS || frame_physical>=PHYSICAL_LIMIT ||
       (frame_physical&((uint64_t)PAGE_SIZE-1u))!=0u) return 0;
    const uint32_t frame_page=(uint32_t)(frame_physical>>PAGE_SHIFT);
    /* Data leaves must not alias frames reserved for page-table structures. */
    if(page_table_page_is_registered(frame_page)) return 0;
    /* Never create a leaf that points at a reserved, free, or unowned frame. */
    if(!page_is_owned(frame_page) || !page_is_allocated(frame_page)) return 0;
    if(physical_page_mapping_references[frame_page]==UINT16_MAX) return 0;
    if(!page_table_leaf_entry_build(frame_physical,flags,&entry)) return 0;
    volatile uint64_t *table=(volatile uint64_t *)(uintptr_t)table_physical;
    if(table[slot]!=0u) return 0;
    table[slot]=entry;
    ++physical_page_mapping_references[frame_page];
    struct page_table_transaction_leaf *leaf=&txn->leaves[txn->leaf_count++];
    leaf->table_physical=table_physical;leaf->expected_entry=entry;
    leaf->frame_physical=frame_physical;leaf->slot=slot;return 1;
}

/*
 * Remove one 4 KiB leaf created by this detached transaction. This is a
 * permanent removal from the transaction journal: a later rollback will
 * not recreate it. The table itself remains transaction-owned.
 */
static int page_table_transaction_unmap_leaf(struct page_table_transaction *txn,
                                             uint64_t table_physical,
                                             uint32_t slot)
{
    if(txn==(struct page_table_transaction *)0 ||
       txn->leaf_count>txn->leaf_capacity ||
       txn->leaf_capacity>PAGE_TABLE_TXN_MAX_LEAVES ||
       slot>=512u ||
       table_physical<FIRST_ALLOCATABLE_ADDRESS ||
       table_physical>=PHYSICAL_LIMIT ||
       (table_physical&((uint64_t)PAGE_SIZE-1u))!=0u ||
       !page_table_transaction_contains_allocation(txn,table_physical) ||
       !page_table_page_is_registered((uint32_t)(table_physical>>PAGE_SHIFT))) return 0;

    uint32_t journal_index=txn->leaf_count;
    for(uint32_t i=0u;i<txn->leaf_count;++i) {
        if(txn->leaves[i].table_physical==table_physical &&
           txn->leaves[i].slot==slot) {
            journal_index=i;
            break;
        }
    }
    if(journal_index==txn->leaf_count) return 0;

    const struct page_table_transaction_leaf leaf=txn->leaves[journal_index];
    if(leaf.frame_physical<FIRST_ALLOCATABLE_ADDRESS ||
       leaf.frame_physical>=PHYSICAL_LIMIT ||
       (leaf.frame_physical&((uint64_t)PAGE_SIZE-1u))!=0u ||
       (leaf.expected_entry&PAGE_ENTRY_PRESENT)==0u ||
       leaf.expected_entry!=(leaf.frame_physical|
           ((uint64_t)leaf.expected_entry&~PAGE_ENTRY_ADDRESS_MASK))) return 0;

    const uint32_t frame_page=(uint32_t)(leaf.frame_physical>>PAGE_SHIFT);
    if(!page_is_owned(frame_page) || !page_is_allocated(frame_page) ||
       page_table_page_is_registered(frame_page)) return 0;
    uint32_t journal_references=0u;
    for(uint32_t i=0u;i<txn->leaf_count;++i)
        if(txn->leaves[i].frame_physical==leaf.frame_physical)
            ++journal_references;
    if((uint32_t)physical_page_mapping_references[frame_page]<journal_references)
        return 0;

    volatile uint64_t *table=(volatile uint64_t *)(uintptr_t)table_physical;
    if(table[slot]!=leaf.expected_entry ||
       physical_page_mapping_references[frame_page]==0u) return 0;

    /* All validation is complete; now mutate the detached leaf and journal. */
    table[slot]=0u;
    --physical_page_mapping_references[frame_page];
    for(uint32_t i=journal_index+1u;i<txn->leaf_count;++i)
        txn->leaves[i-1u]=txn->leaves[i];
    --txn->leaf_count;
    txn->leaves[txn->leaf_count].table_physical=0u;
    txn->leaves[txn->leaf_count].expected_entry=0u;
    txn->leaves[txn->leaf_count].frame_physical=0u;
    txn->leaves[txn->leaf_count].slot=0u;
    return 1;
}

/*
 * Split a 2 MiB PDE only inside a transaction-owned detached PD.
 * PAT-large is rejected until PAT semantics are explicitly supported.
 */
static int page_table_transaction_split_2m(struct page_table_transaction *txn,uint64_t pd_physical,uint32_t slot)
{
    if(txn==(struct page_table_transaction *)0 || slot>=512u ||
       txn->split_count>txn->split_capacity || txn->split_capacity>PAGE_TABLE_TXN_MAX_SPLITS ||
       txn->split_count>=txn->split_capacity || txn->split_count>=PAGE_TABLE_TXN_MAX_SPLITS ||
       txn->link_count>=txn->link_capacity || txn->allocation_count>=txn->allocation_capacity ||
       !page_table_transaction_contains_allocation(txn,pd_physical)) return 0;
    volatile uint64_t *pd=(volatile uint64_t *)(uintptr_t)pd_physical;
    const uint64_t large_entry=pd[slot];
    if((large_entry&(PAGE_ENTRY_PRESENT|PAGE_ENTRY_LARGE))!=(PAGE_ENTRY_PRESENT|PAGE_ENTRY_LARGE) ||
       !page_table_entry_high_bits_valid(large_entry) ||
       (large_entry&PAGE_2M_RESERVED_LOW_MASK)!=0u || (large_entry&PAGE_ENTRY_PAT_LARGE)!=0u ||
       (large_entry&~(PAGE_ENTRY_ADDRESS_MASK|PAGE_ENTRY_LARGE|PAGE_SPLIT_LEAF_FLAGS))!=0u) return 0;
    const uint64_t physical_base=large_entry&PAGE_2M_MASK;
    if((physical_base&(PAGE_MAPPING_SIZE_2M-1u))!=0u || physical_base>=PHYSICAL_LIMIT ||
       PAGE_MAPPING_SIZE_2M>PHYSICAL_LIMIT-physical_base) return 0;
    const uint64_t leaf_flags=large_entry&PAGE_SPLIT_LEAF_FLAGS;
    const uint64_t link_flags=large_entry&(PAGE_ENTRY_PRESENT|PAGE_ENTRY_WRITABLE|PAGE_ENTRY_USER|PAGE_ENTRY_WRITE_THROUGH|PAGE_ENTRY_CACHE_DISABLE);
    const uint64_t pt_physical=page_table_transaction_allocate(txn);
    if(pt_physical==0u)return 0;
    volatile uint64_t *pt=(volatile uint64_t *)(uintptr_t)pt_physical;
    for(uint32_t i=0u;i<512u;++i){
        uint64_t entry=0u;
        if(!page_table_leaf_entry_build(physical_base+((uint64_t)i*PAGE_MAPPING_SIZE_4K),leaf_flags,&entry)){
            for(uint32_t j=0u;j<i;++j)pt[j]=0u;
            return 0;
        }
        pt[i]=entry;
    }
    /* Replace the huge leaf only after the complete child table is prepared. */
    pd[slot]=0u;
    if(!page_table_transaction_link_child(txn,pd_physical,slot,pt_physical,link_flags)){
        pd[slot]=large_entry;
        for(uint32_t i=0u;i<512u;++i)pt[i]=0u;
        return 0;
    }
    struct page_table_transaction_split *split=&txn->splits[txn->split_count++];
    split->parent_physical=pd_physical;split->child_physical=pt_physical;
    split->original_large_entry=large_entry;split->physical_base=physical_base;
    split->leaf_flags=leaf_flags;split->slot=slot;
    return 1;
}

static int page_table_transaction_rollback(struct page_table_transaction *txn)
{
    if(txn==(struct page_table_transaction *)0 || txn->allocation_count>txn->allocation_capacity || txn->allocation_capacity>PAGE_TABLE_TXN_MAX_ALLOCATIONS ||
       txn->link_count>txn->link_capacity || txn->link_capacity>PAGE_TABLE_TXN_MAX_LINKS ||
       txn->leaf_count>txn->leaf_capacity || txn->leaf_capacity>PAGE_TABLE_TXN_MAX_LEAVES ||
       txn->split_count>txn->split_capacity || txn->split_capacity>PAGE_TABLE_TXN_MAX_SPLITS)return 0;
    /* Validate every journal before the first destructive rollback step. */
    for(uint32_t i=0u;i<txn->allocation_count;++i){
        const uint64_t physical=txn->allocations[i];
        if(physical==0u || (physical&((uint64_t)PAGE_SIZE-1u))!=0u || physical<FIRST_ALLOCATABLE_ADDRESS ||
           physical>=PHYSICAL_LIMIT || !page_table_page_is_registered((uint32_t)(physical>>PAGE_SHIFT)))return 0;
        for(uint32_t j=0u;j<i;++j)if(txn->allocations[j]==physical)return 0;
    }
    for(uint32_t i=0u;i<txn->link_count;++i){
        const struct page_table_transaction_link link=txn->links[i];
        if(link.slot>=512u || link.parent_physical==link.child_physical ||
           !page_table_transaction_contains_allocation(txn,link.parent_physical) ||
           !page_table_transaction_contains_allocation(txn,link.child_physical))return 0;
        const uint32_t pp=(uint32_t)(link.parent_physical>>PAGE_SHIFT),cp=(uint32_t)(link.child_physical>>PAGE_SHIFT);
        if(!page_table_page_is_registered(pp)||!page_table_page_is_registered(cp)||
           !page_table_parent_metadata_consistent(pp)||!page_table_parent_metadata_consistent(cp)||
           !page_table_parent_relation_matches(cp,pp,link.slot))return 0;
        volatile uint64_t *parent=(volatile uint64_t *)(uintptr_t)link.parent_physical;
        if((parent[link.slot]&PAGE_ENTRY_PRESENT)==0u||(parent[link.slot]&PAGE_ENTRY_ADDRESS_MASK)!=link.child_physical)return 0;
    }
    for(uint32_t i=0u;i<txn->leaf_count;++i){
        const struct page_table_transaction_leaf leaf=txn->leaves[i];
        if(leaf.slot>=512u||!page_table_transaction_contains_allocation(txn,leaf.table_physical)||
           !page_table_page_is_registered((uint32_t)(leaf.table_physical>>PAGE_SHIFT))||
           leaf.frame_physical<FIRST_ALLOCATABLE_ADDRESS||leaf.frame_physical>=PHYSICAL_LIMIT||
           (leaf.frame_physical&((uint64_t)PAGE_SIZE-1u))!=0u||
           leaf.expected_entry!=(leaf.frame_physical|((uint64_t)leaf.expected_entry&~PAGE_ENTRY_ADDRESS_MASK)))return 0;
        /* Count aliases already present in this journal before any mutation. */
        uint32_t earlier_frame_references=0u;
        for(uint32_t j=0u;j<i;++j)
            if(txn->leaves[j].frame_physical==leaf.frame_physical)++earlier_frame_references;
        if((uint32_t)physical_page_mapping_references[(uint32_t)(leaf.frame_physical>>PAGE_SHIFT)]<=earlier_frame_references)return 0;
        volatile uint64_t *table=(volatile uint64_t *)(uintptr_t)leaf.table_physical;
        if(leaf.expected_entry==0u||table[leaf.slot]!=leaf.expected_entry)return 0;
        for(uint32_t j=0u;j<i;++j)if(txn->leaves[j].table_physical==leaf.table_physical&&txn->leaves[j].slot==leaf.slot)return 0;
    }
    for(uint32_t i=0u;i<txn->split_count;++i){
        const struct page_table_transaction_split split=txn->splits[i];
        if(split.slot>=512u||!page_table_transaction_contains_allocation(txn,split.parent_physical)||
           !page_table_transaction_contains_allocation(txn,split.child_physical)||
           (split.physical_base&(PAGE_MAPPING_SIZE_2M-1u))!=0u||
           split.physical_base>=PHYSICAL_LIMIT||PAGE_MAPPING_SIZE_2M>PHYSICAL_LIMIT-split.physical_base||
           (split.leaf_flags&~PAGE_SPLIT_LEAF_FLAGS)!=0u||
           (split.leaf_flags&PAGE_ENTRY_PRESENT)==0u||
           split.original_large_entry!=(split.physical_base|split.leaf_flags|PAGE_ENTRY_LARGE))return 0;
        for(uint32_t j=0u;j<i;++j)
            if(txn->splits[j].parent_physical==split.parent_physical&&txn->splits[j].slot==split.slot)return 0;
        int matching_link=0;
        for(uint32_t j=0u;j<txn->link_count;++j)
            if(txn->links[j].parent_physical==split.parent_physical&&txn->links[j].child_physical==split.child_physical&&txn->links[j].slot==split.slot)matching_link=1;
        if(!matching_link)return 0;
        volatile uint64_t *parent=(volatile uint64_t *)(uintptr_t)split.parent_physical;
        volatile uint64_t *child=(volatile uint64_t *)(uintptr_t)split.child_physical;
        if((parent[split.slot]&PAGE_ENTRY_ADDRESS_MASK)!=split.child_physical||
           (parent[split.slot]&PAGE_ENTRY_PRESENT)==0u)return 0;
        for(uint32_t j=0u;j<512u;++j){
            uint64_t expected=0u;
            if(!page_table_leaf_entry_build(split.physical_base+((uint64_t)j*PAGE_MAPPING_SIZE_4K),split.leaf_flags,&expected)||child[j]!=expected)return 0;
        }
    }
    /* Clear split-generated 4 KiB leaves before unlinking their child tables. */
    for(uint32_t i=txn->split_count;i!=0u;--i){
        const struct page_table_transaction_split split=txn->splits[i-1u];
        volatile uint64_t *child=(volatile uint64_t *)(uintptr_t)split.child_physical;
        for(uint32_t j=0u;j<512u;++j)child[j]=0u;
    }
    while(txn->leaf_count!=0u){
        const uint32_t i=txn->leaf_count-1u;const struct page_table_transaction_leaf leaf=txn->leaves[i];
        volatile uint64_t *table=(volatile uint64_t *)(uintptr_t)leaf.table_physical;
        if(table[leaf.slot]!=leaf.expected_entry)return 0;
        const uint32_t frame_page=(uint32_t)(leaf.frame_physical>>PAGE_SHIFT);
        if(physical_page_mapping_references[frame_page]==0u)return 0;
        table[leaf.slot]=0u;
        --physical_page_mapping_references[frame_page];
        txn->leaves[i].table_physical=0u;txn->leaves[i].expected_entry=0u;
        txn->leaves[i].frame_physical=0u;txn->leaves[i].slot=0u;txn->leaf_count=i;
    }
    while(txn->link_count!=0u){
        const uint32_t i=txn->link_count-1u;const struct page_table_transaction_link link=txn->links[i];
        if(!page_table_detached_unlink_child(link.parent_physical,link.slot,link.child_physical))return 0;
        txn->links[i].parent_physical=0u;txn->links[i].child_physical=0u;txn->links[i].slot=0u;txn->link_count=i;
    }
    /*
     * Split parents are transaction-owned allocations. Once the child is
     * unlinked, keep the original slot empty so the parent table can be
     * released during rollback; restoring the old huge PDE would make it
     * non-empty and correctly block page_table_page_release().
     */
    while(txn->allocation_count!=0u){
        const uint32_t i=txn->allocation_count-1u;const uint64_t physical=txn->allocations[i];
        if(physical==0u||!page_table_page_release(physical))return 0;
        txn->allocations[i]=0u;txn->allocation_count=i;
    }
    /* A completed rollback must not retain references to released split pages. */
    while(txn->split_count!=0u){
        const uint32_t i=txn->split_count-1u;
        txn->splits[i].parent_physical=0u;
        txn->splits[i].child_physical=0u;
        txn->splits[i].original_large_entry=0u;
        txn->splits[i].physical_base=0u;
        txn->splits[i].leaf_flags=0u;
        txn->splits[i].slot=0u;
        txn->split_count=i;
    }
    return 1;
}

static int page_table_transaction_validation_test(void)
{
    const uint32_t before=physical_pages_allocated;struct page_table_transaction txn;
    page_table_transaction_initialize(&txn,3u);
    const uint64_t a=page_table_transaction_allocate(&txn),b=page_table_transaction_allocate(&txn),c=page_table_transaction_allocate(&txn);
    if(a==0u||b==0u||c==0u||a==b||a==c||b==c||txn.allocation_count!=3u||physical_pages_allocated!=before+3u)return 0;
    if(page_table_transaction_allocate(&txn)!=0u||!page_table_transaction_rollback(&txn)||physical_pages_allocated!=before||!physical_memory_accounting_valid())return 0;
    page_table_transaction_initialize(&txn,4u);txn.link_capacity=2u;
    const uint64_t root=page_table_transaction_allocate(&txn),child=page_table_transaction_allocate(&txn),grand=page_table_transaction_allocate(&txn),spare=page_table_transaction_allocate(&txn);
    if(root==0u||child==0u||grand==0u||spare==0u||
       !page_table_transaction_link_child(&txn,root,5u,child,PAGE_ENTRY_PRESENT|PAGE_ENTRY_WRITABLE)||
       !page_table_transaction_link_child(&txn,child,9u,grand,PAGE_ENTRY_PRESENT|PAGE_ENTRY_WRITABLE)||
       page_table_transaction_link_child(&txn,root,6u,spare,PAGE_ENTRY_PRESENT|PAGE_ENTRY_WRITABLE)||
       ((volatile uint64_t *)(uintptr_t)root)[6]!=0u||!page_table_transaction_rollback(&txn)||
       physical_pages_allocated!=before||!physical_memory_accounting_valid())return 0;
    /* Leaf entries are cleared before parent links and table allocations. */
    page_table_transaction_initialize(&txn,2u);
    const uint64_t pml4=page_table_transaction_allocate(&txn),pt=page_table_transaction_allocate(&txn);
    const uint64_t data=physical_page_allocate();
    if(pml4==0u||pt==0u||data==0u||
       !page_table_transaction_link_child(&txn,pml4,2u,pt,PAGE_ENTRY_PRESENT|PAGE_ENTRY_WRITABLE)||
       !page_table_transaction_map_leaf(&txn,pt,17u,data,PAGE_ENTRY_PRESENT|PAGE_ENTRY_WRITABLE)||
       !page_table_transaction_map_leaf(&txn,pt,18u,data,PAGE_ENTRY_PRESENT|PAGE_ENTRY_WRITABLE)||
       ((volatile uint64_t *)(uintptr_t)pt)[17]==0u||
       physical_page_mapping_references[(uint32_t)(data>>PAGE_SHIFT)]!=2u||
       physical_page_free(data))return 0;
    const uint64_t saved_leaf=((volatile uint64_t *)(uintptr_t)pt)[17];
    ((volatile uint64_t *)(uintptr_t)pt)[17]=saved_leaf|PAGE_ENTRY_ACCESSED;
    if(page_table_transaction_rollback(&txn)||txn.leaf_count!=2u||txn.link_count!=1u||txn.allocation_count!=2u||
       physical_page_mapping_references[(uint32_t)(data>>PAGE_SHIFT)]!=2u||
       ((volatile uint64_t *)(uintptr_t)pt)[17]!=(saved_leaf|PAGE_ENTRY_ACCESSED))return 0;
    ((volatile uint64_t *)(uintptr_t)pt)[17]=saved_leaf;
    /* An under-counted alias journal must fail before clearing either leaf. */
    physical_page_mapping_references[(uint32_t)(data>>PAGE_SHIFT)]=1u;
    if(page_table_transaction_rollback(&txn)||txn.leaf_count!=2u||
       ((volatile uint64_t *)(uintptr_t)pt)[17]!=saved_leaf||
       ((volatile uint64_t *)(uintptr_t)pt)[18]!=saved_leaf||
       physical_page_mapping_references[(uint32_t)(data>>PAGE_SHIFT)]!=1u)return 0;
    physical_page_mapping_references[(uint32_t)(data>>PAGE_SHIFT)]=2u;
    if(!page_table_transaction_rollback(&txn)||
       physical_page_mapping_references[(uint32_t)(data>>PAGE_SHIFT)]!=0u||
       !physical_page_free(data)||physical_pages_allocated!=before||!physical_memory_accounting_valid())return 0;
    /* Invalid frame/flags/slot and occupied slot must leave journal unchanged. */
    page_table_transaction_initialize(&txn,1u);const uint64_t only=page_table_transaction_allocate(&txn);
    const uint64_t released_frame=physical_page_allocate();
    if(only==0u||released_frame==0u||!physical_page_free(released_frame)||
       page_table_transaction_map_leaf(&txn,only,512u,FIRST_ALLOCATABLE_ADDRESS,PAGE_ENTRY_PRESENT)||
       page_table_transaction_map_leaf(&txn,only,1u,PHYSICAL_LIMIT,PAGE_ENTRY_PRESENT)||
       page_table_transaction_map_leaf(&txn,only,1u,FIRST_ALLOCATABLE_ADDRESS,PAGE_ENTRY_PRESENT)||
       page_table_transaction_map_leaf(&txn,only,1u,only,PAGE_ENTRY_PRESENT)||
       page_table_transaction_map_leaf(&txn,only,1u,released_frame,PAGE_ENTRY_PRESENT)||
       page_table_transaction_map_leaf(&txn,only,1u,FIRST_ALLOCATABLE_ADDRESS,PAGE_ENTRY_WRITABLE)||
       txn.leaf_count!=0u||!page_table_transaction_rollback(&txn)||physical_pages_allocated!=before||!physical_memory_accounting_valid())return 0;
    /* Detached unmap removes one journaled alias without freeing its frame. */
    page_table_transaction_initialize(&txn,2u);
    const uint64_t unmap_pt=page_table_transaction_allocate(&txn);
    const uint64_t unmap_data=physical_page_allocate();
    if(unmap_pt==0u||unmap_data==0u||
       !page_table_transaction_map_leaf(&txn,unmap_pt,31u,unmap_data,PAGE_ENTRY_PRESENT|PAGE_ENTRY_WRITABLE)||
       !page_table_transaction_map_leaf(&txn,unmap_pt,32u,unmap_data,PAGE_ENTRY_PRESENT|PAGE_ENTRY_WRITABLE)||
       physical_page_mapping_references[(uint32_t)(unmap_data>>PAGE_SHIFT)]!=2u||
       !page_table_transaction_unmap_leaf(&txn,unmap_pt,31u)||
       txn.leaf_count!=1u||
       ((volatile uint64_t *)(uintptr_t)unmap_pt)[31]!=0u||
       ((volatile uint64_t *)(uintptr_t)unmap_pt)[32]==0u||
       physical_page_mapping_references[(uint32_t)(unmap_data>>PAGE_SHIFT)]!=1u||
       physical_page_free(unmap_data))return 0;
    physical_page_mapping_references[(uint32_t)(unmap_data>>PAGE_SHIFT)]=1u;
    if(page_table_transaction_unmap_leaf(&txn,unmap_pt,31u)||
       txn.leaf_count!=1u||
       ((volatile uint64_t *)(uintptr_t)unmap_pt)[31]!=0u||
       ((volatile uint64_t *)(uintptr_t)unmap_pt)[32]==0u||
       physical_page_mapping_references[(uint32_t)(unmap_data>>PAGE_SHIFT)]!=1u)return 0;
    /* The failed repeat-unmap must preserve the one remaining alias reference. */
    const uint64_t unmap_saved=((volatile uint64_t *)(uintptr_t)unmap_pt)[32];
    ((volatile uint64_t *)(uintptr_t)unmap_pt)[32]=unmap_saved|PAGE_ENTRY_ACCESSED;
    if(page_table_transaction_unmap_leaf(&txn,unmap_pt,32u)||
       txn.leaf_count!=1u||
       physical_page_mapping_references[(uint32_t)(unmap_data>>PAGE_SHIFT)]!=1u||
       ((volatile uint64_t *)(uintptr_t)unmap_pt)[32]!=(unmap_saved|PAGE_ENTRY_ACCESSED))return 0;
    ((volatile uint64_t *)(uintptr_t)unmap_pt)[32]=unmap_saved;
    if(!page_table_transaction_unmap_leaf(&txn,unmap_pt,32u)||
       txn.leaf_count!=0u||
       physical_page_mapping_references[(uint32_t)(unmap_data>>PAGE_SHIFT)]!=0u||
       ((volatile uint64_t *)(uintptr_t)unmap_pt)[32]!=0u||
       !page_table_transaction_rollback(&txn)||
       !physical_page_free(unmap_data)||
       physical_pages_allocated!=before||
       !physical_memory_accounting_valid())return 0;
    /* Split a mapped detached 2 MiB leaf and verify translation remains identical. */
    page_table_transaction_initialize(&txn,4u);
    const uint64_t split_root=page_table_transaction_allocate(&txn);
    const uint64_t split_pdpt=page_table_transaction_allocate(&txn);
    const uint64_t split_pd=page_table_transaction_allocate(&txn);
    if(split_root==0u||split_pdpt==0u||split_pd==0u||
       !page_table_transaction_link_child(&txn,split_root,0u,split_pdpt,
           PAGE_ENTRY_PRESENT|PAGE_ENTRY_WRITABLE|PAGE_ENTRY_USER)||
       !page_table_transaction_link_child(&txn,split_pdpt,0u,split_pd,
           PAGE_ENTRY_PRESENT|PAGE_ENTRY_WRITABLE|PAGE_ENTRY_USER))return 0;
    volatile uint64_t *split_entries=(volatile uint64_t *)(uintptr_t)split_pd;
    const uint64_t original_large=0x02000000ull|PAGE_ENTRY_PRESENT|PAGE_ENTRY_WRITABLE|PAGE_ENTRY_USER|PAGE_ENTRY_LARGE;
    split_entries[23]=original_large;
    const uint64_t split_virtual=(23ull*PAGE_MAPPING_SIZE_2M)+(257ull*PAGE_MAPPING_SIZE_4K)+0x167ull;
    uint64_t split_translated=0xfeedfacefeedfaceull,split_permissions=0u;
    if(page_table_translate_access_from_root(split_root,split_virtual,&split_translated,&split_permissions)!=1||
       split_translated!=0x02000000ull+(257ull*PAGE_MAPPING_SIZE_4K)+0x167ull||
       split_permissions!=(PAGE_ENTRY_PRESENT|PAGE_ENTRY_WRITABLE|PAGE_ENTRY_USER))return 0;
    if(!page_table_transaction_split_2m(&txn,split_pd,23u)||txn.split_count!=1u||
       txn.link_count!=3u||txn.allocation_count!=4u)return 0;
    const uint64_t split_pt=txn.splits[0].child_physical;
    volatile uint64_t *split_table=(volatile uint64_t *)(uintptr_t)split_pt;
    for(uint32_t i=0u;i<512u;++i){
        const uint64_t expected=(0x02000000ull+((uint64_t)i*PAGE_MAPPING_SIZE_4K))|
            PAGE_ENTRY_PRESENT|PAGE_ENTRY_WRITABLE|PAGE_ENTRY_USER;
        if(split_table[i]!=expected)return 0;
    }
    split_translated=0xfeedfacefeedfaceull;split_permissions=0u;
    if(page_table_translate_access_from_root(split_root,split_virtual,&split_translated,&split_permissions)!=1||
       split_translated!=0x02000000ull+(257ull*PAGE_MAPPING_SIZE_4K)+0x167ull||
       split_permissions!=(PAGE_ENTRY_PRESENT|PAGE_ENTRY_WRITABLE|PAGE_ENTRY_USER))return 0;
    const uint64_t saved_split_leaf=split_table[257];
    split_table[257]=saved_split_leaf|PAGE_ENTRY_ACCESSED;
    if(page_table_transaction_rollback(&txn)||txn.split_count!=1u||txn.link_count!=3u||txn.allocation_count!=4u||
       split_table[257]!=(saved_split_leaf|PAGE_ENTRY_ACCESSED))return 0;
    split_table[257]=saved_split_leaf;
    if(!page_table_transaction_rollback(&txn)||split_entries[23]!=0u||
       txn.split_count!=0u||txn.leaf_count!=0u||txn.link_count!=0u||txn.allocation_count!=0u||
       physical_pages_allocated!=before||!physical_memory_accounting_valid())return 0;
    /* PAT and reserved low bits are rejected without allocation or mutation. */
    page_table_transaction_initialize(&txn,2u);
    const uint64_t reject_pd=page_table_transaction_allocate(&txn);
    if(reject_pd==0u)return 0;
    volatile uint64_t *reject_entries=(volatile uint64_t *)(uintptr_t)reject_pd;
    reject_entries[7]=original_large|PAGE_ENTRY_PAT_LARGE;
    if(page_table_transaction_split_2m(&txn,reject_pd,7u)||txn.allocation_count!=1u||reject_entries[7]!=(original_large|PAGE_ENTRY_PAT_LARGE))return 0;
    reject_entries[7]=original_large|0x2000ull;
    if(page_table_transaction_split_2m(&txn,reject_pd,7u)||txn.allocation_count!=1u||reject_entries[7]!=(original_large|0x2000ull))return 0;
    reject_entries[7]=0u;
    if(!page_table_transaction_rollback(&txn)||physical_pages_allocated!=before||!physical_memory_accounting_valid())return 0;
    return 1;
}


/*
 * First detached address-space lifecycle slice.
 * Version 1 deliberately owns one empty PML4 root only. It does not adopt
 * transaction-built subtrees, activate CR3, or perform TLB operations.
 */
#define PAGE_TABLE_ADDRESS_SPACE_UNINITIALIZED 0u
#define PAGE_TABLE_ADDRESS_SPACE_BUILDING 1u
#define PAGE_TABLE_ADDRESS_SPACE_SEALED 2u
#define PAGE_TABLE_ADDRESS_SPACE_DEAD 3u

struct page_table_address_space {
    uint64_t root_physical;
    uint32_t state;
    uint32_t generation;
    uint32_t owned_page_count;
    struct page_table_transaction owned;
};

static int page_table_address_space_initialize(struct page_table_address_space *space)
{
    if (space == (struct page_table_address_space *)0 ||
        space->state != PAGE_TABLE_ADDRESS_SPACE_UNINITIALIZED ||
        space->root_physical != 0u || space->generation != 0u ||
        space->owned_page_count != 0u) return 0;
    space->root_physical = 0u;
    space->generation = 0u;
    space->owned_page_count = 0u;
    page_table_transaction_initialize(&space->owned, 0u);
    return 1;
}

/*
 * Validate a transaction-owned address-space graph without changing it.
 * Explicit 4 KiB leaves and journaled 2 MiB-to-4 KiB splits are supported.
 * Split-generated PTEs are verified as a complete inherited 512-entry set.
 * Allocation order is parent-before-child so rollback can unlink in reverse.
 */
static int page_table_address_space_owned_graph_valid(
    const struct page_table_address_space *space)
{
    if (space == (const struct page_table_address_space *)0 ||
        (space->state != PAGE_TABLE_ADDRESS_SPACE_BUILDING &&
         space->state != PAGE_TABLE_ADDRESS_SPACE_SEALED) ||
        space->root_physical < FIRST_ALLOCATABLE_ADDRESS ||
        space->root_physical >= PHYSICAL_LIMIT ||
        (space->root_physical & ((uint64_t)PAGE_SIZE - 1u)) != 0u ||
        space->owned_page_count == 0u ||
        space->owned_page_count > PAGE_TABLE_TXN_MAX_ALLOCATIONS)
        return 0;

    const struct page_table_transaction *txn = &space->owned;
    if (txn->allocation_count != space->owned_page_count ||
        txn->allocation_count > txn->allocation_capacity ||
        txn->allocation_capacity > PAGE_TABLE_TXN_MAX_ALLOCATIONS ||
        txn->link_count > txn->link_capacity ||
        txn->link_capacity > PAGE_TABLE_TXN_MAX_LINKS ||
        txn->leaf_count > txn->leaf_capacity ||
        txn->leaf_capacity > PAGE_TABLE_TXN_MAX_LEAVES ||
        txn->split_count > txn->split_capacity ||
        txn->split_capacity > PAGE_TABLE_TXN_MAX_SPLITS ||
        txn->allocation_count == 0u ||
        txn->allocations[0] != space->root_physical ||
        txn->link_count + 1u != txn->allocation_count)
        return 0;

    for (uint32_t i = 0u; i < txn->allocation_count; ++i) {
        const uint64_t physical = txn->allocations[i];
        if (physical < FIRST_ALLOCATABLE_ADDRESS || physical >= PHYSICAL_LIMIT ||
            (physical & ((uint64_t)PAGE_SIZE - 1u)) != 0u)
            return 0;
        const uint32_t page = (uint32_t)(physical >> PAGE_SHIFT);
        if (!page_table_page_is_registered(page) ||
            !page_table_parent_metadata_consistent(page) ||
            !page_is_owned(page) || !page_is_allocated(page))
            return 0;
        for (uint32_t j = 0u; j < i; ++j)
            if (txn->allocations[j] == physical) return 0;

        if (i == 0u) {
            if (page_table_page_is_referenced(page) ||
                page_table_parent_page_plus_one[page] != 0u ||
                page_table_parent_slot[page] != 0u)
                return 0;
        } else {
            uint32_t incoming = 0u;
            for (uint32_t j = 0u; j < txn->link_count; ++j)
                if (txn->links[j].child_physical == physical) ++incoming;
            if (incoming != 1u) return 0;
        }
    }

    uint32_t previous_child_index = 0u;
    for (uint32_t i = 0u; i < txn->link_count; ++i) {
        const struct page_table_transaction_link link = txn->links[i];
        if (link.slot >= 512u || link.parent_physical == link.child_physical ||
            !page_table_transaction_contains_allocation(txn, link.parent_physical) ||
            !page_table_transaction_contains_allocation(txn, link.child_physical))
            return 0;
        uint32_t parent_index = txn->allocation_count;
        uint32_t child_index = txn->allocation_count;
        for (uint32_t j = 0u; j < txn->allocation_count; ++j) {
            if (txn->allocations[j] == link.parent_physical) parent_index = j;
            if (txn->allocations[j] == link.child_physical) child_index = j;
        }
        if (parent_index >= child_index || child_index == 0u ||
            (i != 0u && child_index <= previous_child_index)) return 0;
        previous_child_index = child_index;
        const uint32_t parent_page = (uint32_t)(link.parent_physical >> PAGE_SHIFT);
        const uint32_t child_page = (uint32_t)(link.child_physical >> PAGE_SHIFT);
        if (!page_table_parent_relation_matches(child_page, parent_page, link.slot))
            return 0;
        volatile uint64_t *parent =
            (volatile uint64_t *)(uintptr_t)link.parent_physical;
        const uint64_t entry = parent[link.slot];
        if ((entry & PAGE_ENTRY_PRESENT) == 0u ||
            (entry & PAGE_ENTRY_ADDRESS_MASK) != link.child_physical)
            return 0;
        for (uint32_t j = 0u; j < i; ++j)
            if (txn->links[j].parent_physical == link.parent_physical &&
                txn->links[j].slot == link.slot) return 0;
    }

    for (uint32_t i = 0u; i < txn->leaf_count; ++i) {
        const struct page_table_transaction_leaf leaf = txn->leaves[i];
        if (leaf.slot >= 512u ||
            !page_table_transaction_contains_allocation(txn, leaf.table_physical) ||
            leaf.frame_physical < FIRST_ALLOCATABLE_ADDRESS ||
            leaf.frame_physical >= PHYSICAL_LIMIT ||
            (leaf.frame_physical & ((uint64_t)PAGE_SIZE - 1u)) != 0u ||
            (leaf.expected_entry & PAGE_ENTRY_PRESENT) == 0u ||
            leaf.expected_entry != (leaf.frame_physical |
                ((uint64_t)leaf.expected_entry & ~PAGE_ENTRY_ADDRESS_MASK)))
            return 0;
        const uint32_t frame_page = (uint32_t)(leaf.frame_physical >> PAGE_SHIFT);
        if (page_table_page_is_registered(frame_page) ||
            !page_is_owned(frame_page) || !page_is_allocated(frame_page))
            return 0;
        uint64_t rebuilt_entry = 0u;
        if (!page_table_leaf_entry_build(leaf.frame_physical,
                leaf.expected_entry & ~PAGE_ENTRY_ADDRESS_MASK, &rebuilt_entry) ||
            rebuilt_entry != leaf.expected_entry)
            return 0;
        /* A managed 4 KiB leaf belongs only in a PT at depth three below PML4. */
        uint32_t table_page = (uint32_t)(leaf.table_physical >> PAGE_SHIFT);
        uint32_t depth = 0u;
        while (page_table_parent_page_plus_one[table_page] != 0u) {
            const uint32_t parent_page =
                page_table_parent_page_plus_one[table_page] - 1u;
            if (parent_page >= PHYSICAL_PAGE_COUNT || ++depth > 3u)
                return 0;
            table_page = parent_page;
        }
        if (table_page != (uint32_t)(space->root_physical >> PAGE_SHIFT) ||
            depth != 3u)
            return 0;
        uint32_t aliases = 0u;
        for (uint32_t j = 0u; j < txn->leaf_count; ++j) {
            if (txn->leaves[j].frame_physical == leaf.frame_physical) ++aliases;
            if (j < i && txn->leaves[j].table_physical == leaf.table_physical &&
                txn->leaves[j].slot == leaf.slot) return 0;
        }
        if ((uint32_t)physical_page_mapping_references[frame_page] < aliases)
            return 0;
        volatile uint64_t *table =
            (volatile uint64_t *)(uintptr_t)leaf.table_physical;
        if (table[leaf.slot] != leaf.expected_entry) return 0;
    }

    for (uint32_t i = 0u; i < txn->split_count; ++i) {
        const struct page_table_transaction_split split = txn->splits[i];
        if (split.slot >= 512u ||
            !page_table_transaction_contains_allocation(txn, split.parent_physical) ||
            !page_table_transaction_contains_allocation(txn, split.child_physical) ||
            split.parent_physical == split.child_physical ||
            (split.physical_base & (PAGE_MAPPING_SIZE_2M - 1u)) != 0u ||
            split.physical_base >= PHYSICAL_LIMIT ||
            PAGE_MAPPING_SIZE_2M > PHYSICAL_LIMIT - split.physical_base ||
            (split.leaf_flags & ~PAGE_SPLIT_LEAF_FLAGS) != 0u ||
            (split.leaf_flags & PAGE_ENTRY_PRESENT) == 0u ||
            split.original_large_entry !=
                (split.physical_base | split.leaf_flags | PAGE_ENTRY_LARGE) ||
            (split.original_large_entry & PAGE_2M_RESERVED_LOW_MASK) != 0u ||
            (split.original_large_entry & PAGE_ENTRY_PAT_LARGE) != 0u ||
            !page_table_entry_high_bits_valid(split.original_large_entry))
            return 0;

        for (uint32_t j = 0u; j < i; ++j)
            if (txn->splits[j].parent_physical == split.parent_physical &&
                txn->splits[j].slot == split.slot) return 0;

        uint32_t matching_links = 0u;
        const uint64_t expected_link_entry = split.child_physical |
            (split.original_large_entry &
             (PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER |
              PAGE_ENTRY_WRITE_THROUGH | PAGE_ENTRY_CACHE_DISABLE));
        for (uint32_t j = 0u; j < txn->link_count; ++j) {
            const struct page_table_transaction_link link = txn->links[j];
            if (link.parent_physical == split.parent_physical &&
                link.child_physical == split.child_physical &&
                link.slot == split.slot) ++matching_links;
        }
        if (matching_links != 1u) return 0;

        /* The split parent must be a PD exactly two edges below the PML4. */
        uint32_t parent_page = (uint32_t)(split.parent_physical >> PAGE_SHIFT);
        uint32_t depth = 0u;
        while (page_table_parent_page_plus_one[parent_page] != 0u) {
            const uint32_t ancestor =
                page_table_parent_page_plus_one[parent_page] - 1u;
            if (ancestor >= PHYSICAL_PAGE_COUNT || ++depth > 2u) return 0;
            parent_page = ancestor;
        }
        if (parent_page != (uint32_t)(space->root_physical >> PAGE_SHIFT) ||
            depth != 2u) return 0;

        volatile uint64_t *parent =
            (volatile uint64_t *)(uintptr_t)split.parent_physical;
        volatile uint64_t *child =
            (volatile uint64_t *)(uintptr_t)split.child_physical;
        if (parent[split.slot] != expected_link_entry) return 0;

        for (uint32_t j = 0u; j < 512u; ++j) {
            uint64_t expected_leaf = 0u;
            if (!page_table_leaf_entry_build(
                    split.physical_base +
                        ((uint64_t)j * PAGE_MAPPING_SIZE_4K),
                    split.leaf_flags, &expected_leaf) ||
                child[j] != expected_leaf)
                return 0;
        }
    }

    /*
     * Every nonzero entry in an owned table must be accounted for by exactly
     * one child link or one explicit transaction leaf. This rejects hidden
     * mappings and prevents adoption from silently taking unrelated entries.
     */
    for (uint32_t i = 0u; i < txn->allocation_count; ++i) {
        volatile uint64_t *table =
            (volatile uint64_t *)(uintptr_t)txn->allocations[i];
        for (uint32_t slot = 0u; slot < 512u; ++slot) {
            if (table[slot] == 0u) continue;
            uint32_t matches = 0u;
            for (uint32_t j = 0u; j < txn->link_count; ++j)
                if (txn->links[j].parent_physical == txn->allocations[i] &&
                    txn->links[j].slot == slot) ++matches;
            for (uint32_t j = 0u; j < txn->leaf_count; ++j)
                if (txn->leaves[j].table_physical == txn->allocations[i] &&
                    txn->leaves[j].slot == slot) ++matches;
            /*
             * A validated split journal owns every generated PTE in its
             * child PT. These inherited entries are not data-frame refs.
             */
            for (uint32_t j = 0u; j < txn->split_count; ++j)
                if (txn->splits[j].child_physical == txn->allocations[i])
                    ++matches;
            if (matches != 1u) return 0;
        }
    }
    return 1;
}

/*
 * Transfer an entirely detached transaction into an address space.
 * On success the source transaction is emptied; on failure neither object
 * nor any page-table entry/metadata is changed.
 */
static int page_table_address_space_adopt_transaction(
    struct page_table_address_space *space,
    struct page_table_transaction *txn,
    uint64_t root_physical)
{
    if (space == (struct page_table_address_space *)0 ||
        txn == (struct page_table_transaction *)0 ||
        space->state != PAGE_TABLE_ADDRESS_SPACE_UNINITIALIZED ||
        space->root_physical != 0u || space->generation != 0u ||
        space->owned_page_count != 0u ||
        txn->allocation_count == 0u ||
        txn->allocation_count > txn->allocation_capacity ||
        txn->allocation_capacity > PAGE_TABLE_TXN_MAX_ALLOCATIONS ||
        txn->link_count > txn->link_capacity ||
        txn->link_capacity > PAGE_TABLE_TXN_MAX_LINKS ||
        txn->leaf_count > txn->leaf_capacity ||
        txn->leaf_capacity > PAGE_TABLE_TXN_MAX_LEAVES ||
        txn->split_count > txn->split_capacity ||
        txn->split_capacity > PAGE_TABLE_TXN_MAX_SPLITS ||
        txn->allocations[0] != root_physical)
        return 0;

    struct page_table_address_space candidate = { 0 };
    candidate.root_physical = root_physical;
    candidate.state = PAGE_TABLE_ADDRESS_SPACE_BUILDING;
    candidate.generation = 1u;
    candidate.owned_page_count = txn->allocation_count;
    candidate.owned = *txn;
    if (!page_table_address_space_owned_graph_valid(&candidate)) return 0;

    *space = candidate;
    page_table_transaction_initialize(txn, 0u);
    return 1;
}

/*
 * A managed 4 KiB leaf table must be exactly three parent edges below
 * this address space's PML4 root. Split-generated PTs are intentionally excluded.
 */
static int page_table_address_space_is_leaf_table(
    const struct page_table_address_space *space,
    uint64_t table_physical)
{
    if (space == (const struct page_table_address_space *)0 ||
        table_physical < FIRST_ALLOCATABLE_ADDRESS ||
        table_physical >= PHYSICAL_LIMIT ||
        (table_physical & ((uint64_t)PAGE_SIZE - 1u)) != 0u ||
        !page_table_transaction_contains_allocation(
            &space->owned, table_physical))
        return 0;

    /*
     * Split-generated PTs are immutable in this API: their 512 inherited
     * entries are accounted for by the split record, not leaf records.
     * A future overlay journal can safely add/remove entries there.
     */
    for (uint32_t i = 0u; i < space->owned.split_count; ++i)
        if (space->owned.splits[i].child_physical == table_physical)
            return 0;

    uint32_t page = (uint32_t)(table_physical >> PAGE_SHIFT);
    uint32_t depth = 0u;
    if (!page_table_parent_metadata_consistent(page)) return 0;
    while (page_table_parent_page_plus_one[page] != 0u) {
        const uint32_t parent =
            page_table_parent_page_plus_one[page] - 1u;
        if (parent >= PHYSICAL_PAGE_COUNT || ++depth > 3u ||
            !page_table_parent_metadata_consistent(parent))
            return 0;
        page = parent;
    }
    return page == (uint32_t)(space->root_physical >> PAGE_SHIFT) &&
        depth == 3u;
}

/*
 * BUILDING-only leaf operations preserve the transaction journal as the
 * source of truth. Sealed spaces remain immutable through this interface.
 */
static int page_table_address_space_map_4k(
    struct page_table_address_space *space,
    uint64_t table_physical,
    uint32_t slot,
    uint64_t frame_physical,
    uint64_t flags)
{
    uint64_t entry = 0u;
    if (space == (struct page_table_address_space *)0 ||
        space->state != PAGE_TABLE_ADDRESS_SPACE_BUILDING ||
        !page_table_address_space_owned_graph_valid(space) ||
        !page_table_address_space_is_leaf_table(space, table_physical) ||
        slot >= 512u ||
        space->owned.leaf_count >= space->owned.leaf_capacity ||
        !page_table_leaf_entry_build(frame_physical, flags, &entry))
        return 0;

    const uint32_t frame_page = (uint32_t)(frame_physical >> PAGE_SHIFT);
    if (page_table_page_is_registered(frame_page) ||
        !page_is_owned(frame_page) || !page_is_allocated(frame_page) ||
        physical_page_mapping_references[frame_page] == UINT16_MAX)
        return 0;

    volatile uint64_t *table =
        (volatile uint64_t *)(uintptr_t)table_physical;
    if (table[slot] != 0u) return 0;

    if (!page_table_transaction_map_leaf(
            &space->owned, table_physical, slot, frame_physical, flags))
        return 0;
    return page_table_address_space_owned_graph_valid(space);
}

static int page_table_address_space_unmap_4k(
    struct page_table_address_space *space,
    uint64_t table_physical,
    uint32_t slot)
{
    if (space == (struct page_table_address_space *)0 ||
        space->state != PAGE_TABLE_ADDRESS_SPACE_BUILDING ||
        !page_table_address_space_owned_graph_valid(space) ||
        !page_table_address_space_is_leaf_table(space, table_physical) ||
        slot >= 512u)
        return 0;

    if (!page_table_transaction_unmap_leaf(
            &space->owned, table_physical, slot))
        return 0;
    return page_table_address_space_owned_graph_valid(space);
}

static int page_table_address_space_create_detached(struct page_table_address_space *space)
{
    if (space == (struct page_table_address_space *)0 ||
        space->state != PAGE_TABLE_ADDRESS_SPACE_UNINITIALIZED ||
        space->root_physical != 0u || space->owned_page_count != 0u) return 0;

    const uint64_t root = page_table_page_allocate();
    if (root == 0u || root < FIRST_ALLOCATABLE_ADDRESS ||
        root >= PHYSICAL_LIMIT ||
        (root & ((uint64_t)PAGE_SIZE - 1u)) != 0u) {
        if (root != 0u) (void)page_table_page_release(root);
        return 0;
    }

    const uint32_t root_page = (uint32_t)(root >> PAGE_SHIFT);
    if (!page_table_page_is_registered(root_page) ||
        !page_table_parent_metadata_consistent(root_page) ||
        page_table_page_is_referenced(root_page) ||
        !page_is_owned(root_page) || !page_is_allocated(root_page)) {
        (void)page_table_page_release(root);
        return 0;
    }

    volatile uint64_t *entries = (volatile uint64_t *)(uintptr_t)root;
    for (uint32_t i = 0u; i < 512u; ++i) {
        if (entries[i] != 0u) {
            (void)page_table_page_release(root);
            return 0;
        }
    }

    page_table_transaction_initialize(&space->owned, PAGE_TABLE_TXN_MAX_ALLOCATIONS);
    space->owned.allocations[0] = root;
    space->owned.allocation_count = 1u;
    space->root_physical = root;
    space->generation = 1u;
    space->owned_page_count = 1u;
    space->state = PAGE_TABLE_ADDRESS_SPACE_BUILDING;
    return 1;
}

/*
 * Seal v1 only accepts an empty root. This proves root ownership and lifecycle
 * without pretending that transaction-owned child graphs have been adopted.
 */
/*
 * Add one child table to an address space built from its own empty root.
 * Parent depth is derived from validated parent metadata: PML4=0, PDPT=1,
 * PD=2. A PT (depth 3) cannot own another table.
 */
static int page_table_address_space_create_child_table(
    struct page_table_address_space *space,
    uint64_t parent_physical,
    uint32_t slot,
    uint64_t flags,
    uint64_t *child_physical_out)
{
    if (space == (struct page_table_address_space *)0 ||
        child_physical_out == (uint64_t *)0 ||
        space->state != PAGE_TABLE_ADDRESS_SPACE_BUILDING ||
        !page_table_address_space_owned_graph_valid(space) ||
        slot >= 512u ||
        space->owned.allocation_count >= space->owned.allocation_capacity ||
        space->owned.link_count >= space->owned.link_capacity ||
        !page_table_transaction_contains_allocation(&space->owned, parent_physical))
        return 0;

    uint32_t parent_page = (uint32_t)(parent_physical >> PAGE_SHIFT);
    uint32_t depth = 0u;
    if (parent_physical < FIRST_ALLOCATABLE_ADDRESS ||
        parent_physical >= PHYSICAL_LIMIT ||
        (parent_physical & ((uint64_t)PAGE_SIZE - 1u)) != 0u ||
        !page_table_parent_metadata_consistent(parent_page))
        return 0;

    while (page_table_parent_page_plus_one[parent_page] != 0u) {
        const uint32_t ancestor =
            page_table_parent_page_plus_one[parent_page] - 1u;
        if (ancestor >= PHYSICAL_PAGE_COUNT || ++depth > 2u ||
            !page_table_parent_metadata_consistent(ancestor))
            return 0;
        parent_page = ancestor;
    }
    if (parent_page != (uint32_t)(space->root_physical >> PAGE_SHIFT) ||
        ((volatile uint64_t *)(uintptr_t)parent_physical)[slot] != 0u)
        return 0;

    const uint64_t child = page_table_transaction_allocate(&space->owned);
    if (child == 0u) return 0;

    if (!page_table_transaction_link_child(
            &space->owned, parent_physical, slot, child, flags)) {
        if (!page_table_page_release(child)) return 0;
        --space->owned.allocation_count;
        return 0;
    }

    space->owned_page_count = space->owned.allocation_count;
    *child_physical_out = child;
    return page_table_address_space_owned_graph_valid(space);
}

static int page_table_address_space_seal(struct page_table_address_space *space)
{
    if (!page_table_address_space_owned_graph_valid(space)) return 0;
    space->state = PAGE_TABLE_ADDRESS_SPACE_SEALED;
    return 1;
}

/* Translation is read-only and is exposed only after the empty root is sealed. */
static int page_table_address_space_translate(
    const struct page_table_address_space *space,
    uint64_t virtual_address,
    uint64_t *physical_out)
{
    if (space == (const struct page_table_address_space *)0 ||
        space->state != PAGE_TABLE_ADDRESS_SPACE_SEALED ||
        space->root_physical == 0u || physical_out == (uint64_t *)0) return -1;
    return page_table_translate_from_root(
        space->root_physical, virtual_address, physical_out);
}

/*
 * Destroy is restricted to never-active v1 roots. The root must remain empty,
 * unreferenced, and exclusively owned. Data frames are never freed here.
 */
static int page_table_address_space_destroy_detached(
    struct page_table_address_space *space)
{
    if (space == (struct page_table_address_space *)0 ||
        (space->state != PAGE_TABLE_ADDRESS_SPACE_BUILDING &&
         space->state != PAGE_TABLE_ADDRESS_SPACE_SEALED) ||
        !page_table_address_space_owned_graph_valid(space))
        return 0;

    if (!page_table_transaction_rollback(&space->owned)) return 0;
    space->root_physical = 0u;
    space->owned_page_count = 0u;
    space->state = PAGE_TABLE_ADDRESS_SPACE_DEAD;
    return 1;
}

static int page_table_address_space_transaction_adoption_validation_test(void)
{
    const uint32_t allocated_before = physical_pages_allocated;
    struct page_table_transaction txn;
    struct page_table_address_space space = { 0 };
    struct page_table_address_space rejected = { 0 };
    page_table_transaction_initialize(&txn, 4u);

    const uint64_t root = page_table_transaction_allocate(&txn);
    const uint64_t pdpt = page_table_transaction_allocate(&txn);
    const uint64_t pd = page_table_transaction_allocate(&txn);
    const uint64_t pt = page_table_transaction_allocate(&txn);
    const uint64_t data = physical_page_allocate();
    const uint64_t virtual_address =
        (1ull << 39u) | (2ull << 30u) | (3ull << 21u) | (4ull << 12u) | 0x123u;
    uint64_t translated = 0xfeedfacefeedfaceull;

    if (root == 0u || pdpt == 0u || pd == 0u || pt == 0u || data == 0u ||
        !page_table_transaction_link_child(&txn, root, 1u, pdpt,
            PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER) ||
        !page_table_transaction_link_child(&txn, pdpt, 2u, pd,
            PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER) ||
        !page_table_transaction_link_child(&txn, pd, 3u, pt,
            PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER) ||
        !page_table_transaction_map_leaf(&txn, pt, 4u, data,
            PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER))
        return 0;

    /* A forged untracked root entry must prevent adoption without mutation. */
    ((volatile uint64_t *)(uintptr_t)root)[7] =
        PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE;
    if (page_table_address_space_adopt_transaction(&rejected, &txn, root) ||
        txn.allocation_count != 4u || txn.link_count != 3u ||
        txn.leaf_count != 1u || rejected.state != PAGE_TABLE_ADDRESS_SPACE_UNINITIALIZED)
        return 0;
    ((volatile uint64_t *)(uintptr_t)root)[7] = 0u;

    if (!page_table_address_space_initialize(&space) ||
        !page_table_address_space_adopt_transaction(&space, &txn, root) ||
        txn.allocation_count != 0u || txn.link_count != 0u || txn.leaf_count != 0u ||
        space.state != PAGE_TABLE_ADDRESS_SPACE_BUILDING ||
        space.owned_page_count != 4u ||
        !page_table_address_space_unmap_4k(&space, pt, 4u) ||
        physical_page_mapping_references[(uint32_t)(data >> PAGE_SHIFT)] != 0u ||
        !page_table_address_space_map_4k(&space, pt, 4u, data,
            PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER) ||
        physical_page_mapping_references[(uint32_t)(data >> PAGE_SHIFT)] != 1u ||
        !page_table_address_space_map_4k(&space, pt, 5u, data,
            PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER) ||
        physical_page_mapping_references[(uint32_t)(data >> PAGE_SHIFT)] != 2u ||
        !page_table_address_space_unmap_4k(&space, pt, 5u) ||
        physical_page_mapping_references[(uint32_t)(data >> PAGE_SHIFT)] != 1u ||
        page_table_address_space_map_4k(&space, pt, 4u, data,
            PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER) ||
        !page_table_address_space_seal(&space) ||
        space.state != PAGE_TABLE_ADDRESS_SPACE_SEALED ||
        page_table_address_space_translate(&space, virtual_address, &translated) != 1 ||
        translated != data + 0x123u ||
        physical_page_mapping_references[(uint32_t)(data >> PAGE_SHIFT)] != 1u)
        return 0;

    if (!page_table_address_space_destroy_detached(&space) ||
        space.state != PAGE_TABLE_ADDRESS_SPACE_DEAD ||
        space.root_physical != 0u || space.owned_page_count != 0u ||
        physical_page_mapping_references[(uint32_t)(data >> PAGE_SHIFT)] != 0u ||
        !physical_page_free(data) ||
        physical_pages_allocated != allocated_before ||
        !physical_memory_accounting_valid())
        return 0;

    return 1;
}

static int page_table_address_space_split_adoption_validation_test(void)
{
    const uint32_t allocated_before = physical_pages_allocated;
    struct page_table_transaction txn;
    struct page_table_address_space space = { 0 };
    struct page_table_address_space rejected = { 0 };
    page_table_transaction_initialize(&txn, 4u);

    const uint64_t root = page_table_transaction_allocate(&txn);
    const uint64_t pdpt = page_table_transaction_allocate(&txn);
    const uint64_t pd = page_table_transaction_allocate(&txn);
    const uint64_t physical_base = 0x02000000ull;
    const uint64_t original_large =
        physical_base | PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE |
        PAGE_ENTRY_USER | PAGE_ENTRY_LARGE;
    const uint64_t virtual_base =
        (1ull << 39u) | (2ull << 30u) | (3ull << 21u);
    uint64_t translated = 0xfeedfacefeedfaceull;

    if (root == 0u || pdpt == 0u || pd == 0u ||
        !page_table_transaction_link_child(&txn, root, 1u, pdpt,
            PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER) ||
        !page_table_transaction_link_child(&txn, pdpt, 2u, pd,
            PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER))
        return 0;

    ((volatile uint64_t *)(uintptr_t)pd)[3] = original_large;
    if (!page_table_transaction_split_2m(&txn, pd, 3u) ||
        txn.allocation_count != 4u || txn.link_count != 3u ||
        txn.split_count != 1u) return 0;

    const uint64_t pt = txn.splits[0].child_physical;
    volatile uint64_t *pt_entries = (volatile uint64_t *)(uintptr_t)pt;
    const uint64_t expected_corrupt_entry = pt_entries[17];
    pt_entries[17] ^= PAGE_ENTRY_WRITABLE;
    if (page_table_address_space_adopt_transaction(&rejected, &txn, root) ||
        txn.allocation_count != 4u || txn.link_count != 3u ||
        txn.split_count != 1u ||
        rejected.state != PAGE_TABLE_ADDRESS_SPACE_UNINITIALIZED)
        return 0;
    pt_entries[17] = expected_corrupt_entry;

    if (!page_table_address_space_initialize(&space) ||
        !page_table_address_space_adopt_transaction(&space, &txn, root) ||
        txn.allocation_count != 0u || txn.link_count != 0u ||
        txn.leaf_count != 0u || txn.split_count != 0u ||
        space.state != PAGE_TABLE_ADDRESS_SPACE_BUILDING ||
        space.owned_page_count != 4u ||
        !page_table_address_space_seal(&space) ||
        space.state != PAGE_TABLE_ADDRESS_SPACE_SEALED ||
        page_table_address_space_translate(
            &space, virtual_base + 0x123u, &translated) != 1 ||
        translated != physical_base + 0x123u ||
        page_table_address_space_translate(
            &space, virtual_base + 0x1ff123u, &translated) != 1 ||
        translated != physical_base + 0x1ff123u)
        return 0;

    if (!page_table_address_space_destroy_detached(&space) ||
        space.state != PAGE_TABLE_ADDRESS_SPACE_DEAD ||
        space.root_physical != 0u || space.owned_page_count != 0u ||
        physical_pages_allocated != allocated_before ||
        !physical_memory_accounting_valid())
        return 0;

    return 1;
}

static int page_table_address_space_lifecycle_validation_test(void)
{
    const uint32_t allocated_before = physical_pages_allocated;
    struct page_table_address_space space = { 0 };
    struct page_table_address_space building = { 0 };
    uint64_t translated = 0xfeedfacefeedfaceull;

    if (page_table_address_space_initialize((struct page_table_address_space *)0) ||
        page_table_address_space_create_detached((struct page_table_address_space *)0) ||
        !page_table_address_space_initialize(&space) ||
        !page_table_address_space_create_detached(&space) ||
        space.state != PAGE_TABLE_ADDRESS_SPACE_BUILDING ||
        space.root_physical == 0u || space.owned_page_count != 1u ||
        page_table_address_space_translate(&space, 0x1000u, &translated) != -1)
        return 0;

    volatile uint64_t *root =
        (volatile uint64_t *)(uintptr_t)space.root_physical;
    root[0] = PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE;
    if (page_table_address_space_seal(&space) ||
        space.state != PAGE_TABLE_ADDRESS_SPACE_BUILDING ||
        page_table_address_space_destroy_detached(&space) ||
        space.state != PAGE_TABLE_ADDRESS_SPACE_BUILDING) return 0;
    root[0] = 0u;

    if (!page_table_address_space_seal(&space) ||
        space.state != PAGE_TABLE_ADDRESS_SPACE_SEALED ||
        page_table_address_space_translate(&space, 0x1000u, &translated) != 0 ||
        translated != 0xfeedfacefeedfaceull) return 0;

    root[0] = PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE;
    if (page_table_address_space_destroy_detached(&space) ||
        space.state != PAGE_TABLE_ADDRESS_SPACE_SEALED ||
        space.root_physical == 0u) return 0;
    root[0] = 0u;

    if (!page_table_address_space_destroy_detached(&space) ||
        space.state != PAGE_TABLE_ADDRESS_SPACE_DEAD ||
        space.root_physical != 0u || space.owned_page_count != 0u ||
        page_table_address_space_destroy_detached(&space) ||
        physical_pages_allocated != allocated_before ||
        !physical_memory_accounting_valid()) return 0;

    if (!page_table_address_space_initialize(&building) ||
        !page_table_address_space_create_detached(&building) ||
        !page_table_address_space_destroy_detached(&building) ||
        building.state != PAGE_TABLE_ADDRESS_SPACE_DEAD ||
        physical_pages_allocated != allocated_before ||
        !physical_memory_accounting_valid()) return 0;

    /*
     * Build a complete PML4 -> PDPT -> PD -> PT path from a fresh root.
     * This exercises native address-space ownership rather than transaction adoption.
     */
    struct page_table_address_space native = { 0 };
    uint64_t pdpt = 0u, pd = 0u, pt = 0u;
    uint64_t data = 0u;
    translated = 0xfeedfacefeedfaceull;
    if (!page_table_address_space_initialize(&native) ||
        !page_table_address_space_create_detached(&native) ||
        !page_table_address_space_create_child_table(&native,
            native.root_physical, 1u,
            PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER, &pdpt) ||
        !page_table_address_space_create_child_table(&native,
            pdpt, 2u,
            PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER, &pd) ||
        !page_table_address_space_create_child_table(&native,
            pd, 3u,
            PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER, &pt) ||
        native.owned_page_count != 4u ||
        page_table_address_space_create_child_table(&native, pt, 4u,
            PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE, &data) ||
        page_table_address_space_create_child_table(&native, pd, 512u,
            PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE, &data) ||
        page_table_address_space_create_child_table(&native, pd, 4u,
            PAGE_ENTRY_PRESENT | (1ull << 63u), &data) ||
        native.owned_page_count != 4u || data != 0u)
        return 0;

    data = physical_page_allocate();
    const uint64_t native_va =
        (1ull << 39u) | (2ull << 30u) | (3ull << 21u) | (4ull << 12u) | 0x321u;
    if (data == 0u ||
        !page_table_address_space_map_4k(&native, pt, 4u, data,
            PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER) ||
        !page_table_address_space_seal(&native) ||
        page_table_address_space_translate(&native, native_va, &translated) != 1 ||
        translated != data + 0x321u ||
        !page_table_address_space_destroy_detached(&native) ||
        !physical_page_free(data) ||
        physical_pages_allocated != allocated_before ||
        !physical_memory_accounting_valid())
        return 0;

    return 1;
}

static int page_table_page_allocator_validation_test(void)
{
    const uint32_t allocated_before = physical_pages_allocated;
    const uint64_t first = page_table_page_allocate();
    const uint64_t second = page_table_page_allocate();
    const uint64_t third = page_table_page_allocate();

    if (first == 0u || second == 0u || third == 0u || first == second ||
        first == third || second == third ||
        (first & ((uint64_t)PAGE_SIZE - 1u)) != 0u ||
        (second & ((uint64_t)PAGE_SIZE - 1u)) != 0u ||
        physical_pages_allocated != allocated_before + 3u) return 0;

    volatile uint64_t *a = (volatile uint64_t *)(uintptr_t)first;
    volatile uint64_t *b = (volatile uint64_t *)(uintptr_t)second;
    volatile uint64_t *c = (volatile uint64_t *)(uintptr_t)third;
    for (uint32_t i = 0u; i < 512u; ++i) {
        if (a[i] != 0u || b[i] != 0u || c[i] != 0u) return 0;
    }

    /* Generic PMM free must not bypass the dedicated page-table release path. */
    if (physical_page_free(first) ||
        !page_table_page_is_registered((uint32_t)(first >> PAGE_SHIFT)) ||
        !page_is_owned((uint32_t)(first >> PAGE_SHIFT)) ||
        !page_is_allocated((uint32_t)(first >> PAGE_SHIFT))) return 0;

    /* A regular PMM allocation must not be zeroed or freed as a page-table page. */
    const uint64_t ordinary_physical = physical_page_allocate();
    if (ordinary_physical == 0u) return 0;
    volatile uint64_t *ordinary = (volatile uint64_t *)(uintptr_t)ordinary_physical;
    const uint64_t ordinary_pattern = 0x1122334455667788ull;
    ordinary[0] = ordinary_pattern;
    if (page_table_page_release(ordinary_physical) ||
        ordinary[0] != ordinary_pattern) return 0;

    /* Reject stale reference bits before trusting parent metadata. */
    page_table_page_set_referenced((uint32_t)(first >> PAGE_SHIFT));
    if (page_table_detached_link_child(first, 7u, second, PAGE_ENTRY_PRESENT) ||
        page_table_page_is_referenced((uint32_t)(first >> PAGE_SHIFT)) == 0) return 0;
    page_table_page_clear_referenced((uint32_t)(first >> PAGE_SHIFT));

    /* Build and tear down a detached parent-child link without touching CR3. */
    if (!page_table_detached_link_child(first, 7u, second,
                                        PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE) ||
        page_table_detached_link_child(first, 7u, second,
                                       PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE) ||
        page_table_page_release(second) ||
        page_table_detached_link_child(second, 1u, first, PAGE_ENTRY_PRESENT) ||
        page_table_detached_link_child(first, 512u, second, PAGE_ENTRY_PRESENT) ||
        page_table_detached_link_child(first, 8u, ordinary_physical, PAGE_ENTRY_PRESENT) ||
        page_table_detached_unlink_child(first, 8u, second)) return 0;

    /* A missing fast-reference bit must not permit a stale ancestor link. */
    page_table_page_clear_referenced((uint32_t)(second >> PAGE_SHIFT));
    if (page_table_detached_link_child(second, 3u, third, PAGE_ENTRY_PRESENT)) return 0;
    page_table_page_set_referenced((uint32_t)(second >> PAGE_SHIFT));

    /* Build a real three-level detached hierarchy and reject an ancestor cycle. */
    if (!page_table_detached_link_child(second, 3u, third, PAGE_ENTRY_PRESENT) ||
        page_table_detached_link_child(third, 4u, first, PAGE_ENTRY_PRESENT) ||
        page_table_detached_unlink_child(first, 7u, second) ||
        page_table_page_release(second) || page_table_page_release(third)) return 0;

    /* A forged duplicate entry in another parent must not steal the child's relation. */
    c[9] = a[7];
    if (page_table_detached_unlink_child(third, 9u, second) || c[9] != a[7]) return 0;
    c[9] = 0u;
    if (page_table_detached_unlink_child(first, 7u, second) ||
        !page_table_detached_unlink_child(second, 3u, third) ||
        page_table_detached_unlink_child(second, 3u, third) ||
        !page_table_page_release(third) ||
        !page_table_detached_unlink_child(first, 7u, second) ||
        page_table_detached_unlink_child(first, 7u, second) ||
        !page_table_page_release(second)) return 0;

    ordinary[0] = ordinary_pattern;
    if (ordinary[0] != ordinary_pattern ||
        !physical_page_free(ordinary_physical)) return 0;

    /* A non-empty parent cannot be released; clear its entry explicitly first. */
    a[0] = PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE;
    if (page_table_page_release(first) || a[0] != (PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE))
        return 0;
    a[0] = 0u;
    if (!page_table_page_release(first) || page_table_page_release(first) ||
        physical_pages_allocated != allocated_before ||
        !physical_memory_accounting_valid()) return 0;
    return 1;
}

static int page_table_detached_4k_translation_validation_test(void)
{
    const uint32_t allocated_before = physical_pages_allocated;
    const uint64_t root = page_table_page_allocate();
    const uint64_t pdpt = page_table_page_allocate();
    const uint64_t pd = page_table_page_allocate();
    const uint64_t pt = page_table_page_allocate();
    const uint64_t data = physical_page_allocate();
    const uint64_t virtual_address = 0x00405067ull;
    const uint32_t i4 = (uint32_t)((virtual_address >> 39u) & 0x1ffu);
    const uint32_t i3 = (uint32_t)((virtual_address >> 30u) & 0x1ffu);
    const uint32_t i2 = (uint32_t)((virtual_address >> 21u) & 0x1ffu);
    const uint32_t i1 = (uint32_t)((virtual_address >> 12u) & 0x1ffu);
    uint64_t leaf = 0u;
    uint64_t translated = 0xfeedfacefeedfaceull;
    uint64_t effective_flags = 0xfeedfacefeedfaceull;

    if (root == 0u || pdpt == 0u || pd == 0u || pt == 0u || data == 0u ||
        !page_table_leaf_entry_build(data, PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER, &leaf))
        return 0;

    if (!page_table_detached_link_child(root, i4, pdpt,
                                        PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER) ||
        !page_table_detached_link_child(pdpt, i3, pd,
                                        PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER) ||
        !page_table_detached_link_child(pd, i2, pt,
                                        PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER))
        return 0;

    /*
     * Present entries must not direct the read-only walker outside the
     * managed physical window. Each malformed intermediate address is
     * rejected before it can be dereferenced; the output stays untouched.
     */
    volatile uint64_t *root_table = (volatile uint64_t *)(uintptr_t)root;
    translated = 0xfeedfacefeedfaceull;
    root_table[i4] = PHYSICAL_LIMIT | PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE;
    if (page_table_translate_from_root(root, virtual_address, &translated) != -1 ||
        translated != 0xfeedfacefeedfaceull) return 0;
    root_table[i4] = (pdpt & PAGE_ENTRY_ADDRESS_MASK) |
                     PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER;

    volatile uint64_t *pdpt_table = (volatile uint64_t *)(uintptr_t)pdpt;
    pdpt_table[i3] = PHYSICAL_LIMIT | PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE;
    if (page_table_translate_from_root(root, virtual_address, &translated) != -1 ||
        translated != 0xfeedfacefeedfaceull) return 0;
    pdpt_table[i3] = (pd & PAGE_ENTRY_ADDRESS_MASK) |
                     PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER;

    volatile uint64_t *pd_table = (volatile uint64_t *)(uintptr_t)pd;
    pd_table[i2] = PHYSICAL_LIMIT | PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE;
    if (page_table_translate_from_root(root, virtual_address, &translated) != -1 ||
        translated != 0xfeedfacefeedfaceull) return 0;
    pd_table[i2] = (pt & PAGE_ENTRY_ADDRESS_MASK) |
                   PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER;

    /* Reject unsupported high bits at every present level before dereference. */
    translated = 0xfeedfacefeedfaceull;
    root_table[i4] |= (1ull << 52u);
    if (page_table_translate_from_root(root, virtual_address, &translated) != -1 ||
        translated != 0xfeedfacefeedfaceull) return 0;
    root_table[i4] &= ~(1ull << 52u);

    pdpt_table[i3] |= (1ull << 52u);
    if (page_table_translate_from_root(root, virtual_address, &translated) != -1 ||
        translated != 0xfeedfacefeedfaceull) return 0;
    pdpt_table[i3] &= ~(1ull << 52u);

    pd_table[i2] |= (1ull << 52u);
    if (page_table_translate_from_root(root, virtual_address, &translated) != -1 ||
        translated != 0xfeedfacefeedfaceull) return 0;
    pd_table[i2] &= ~(1ull << 52u);

    volatile uint64_t *leaf_table = (volatile uint64_t *)(uintptr_t)pt;
    leaf_table[i1] = leaf;
    leaf_table[i1] |= (1ull << 52u);
    if (page_table_translate_from_root(root, virtual_address, &translated) != -1 ||
        translated != 0xfeedfacefeedfaceull) return 0;
    leaf_table[i1] = leaf;
    if (page_table_translate_from_root(root, virtual_address, &translated) != 1 ||
        translated != data + (virtual_address & 0xfffull))
        return 0;

    /* Effective permissions are the intersection of every present level. */
    effective_flags = 0xfeedfacefeedfaceull;
    if (page_table_translate_access_from_root(root, virtual_address, &translated,
                                              &effective_flags) != 1 ||
        effective_flags != (PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER))
        return 0;

    /* A supervisor-only ancestor removes USER from the effective result. */
    root_table[i4] &= ~PAGE_ENTRY_USER;
    effective_flags = 0xfeedfacefeedfaceull;
    if (page_table_translate_access_from_root(root, virtual_address, &translated,
                                              &effective_flags) != 1 ||
        effective_flags != (PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE)) return 0;
    root_table[i4] |= PAGE_ENTRY_USER;

    /* A read-only ancestor removes WRITABLE from the effective result. */
    root_table[i4] &= ~PAGE_ENTRY_WRITABLE;
    effective_flags = 0xfeedfacefeedfaceull;
    if (page_table_translate_access_from_root(root, virtual_address, &translated,
                                              &effective_flags) != 1 ||
        effective_flags != (PAGE_ENTRY_PRESENT | PAGE_ENTRY_USER)) return 0;
    root_table[i4] |= PAGE_ENTRY_WRITABLE;

    /* A non-present leaf preserves both caller-owned output values. */
    effective_flags = 0xfeedfacefeedfaceull;
    leaf_table[i1] = 0u;
    translated = 0xfeedfacefeedfaceull;
    if (page_table_translate_access_from_root(root, virtual_address, &translated,
                                              &effective_flags) != 0 ||
        translated != 0xfeedfacefeedfaceull ||
        effective_flags != 0xfeedfacefeedfaceull) return 0;

    /* A non-present 4 KiB leaf must preserve the caller's output sentinel. */
    leaf_table[i1] = 0u;
    translated = 0xfeedfacefeedfaceull;
    if (page_table_translate_from_root(root, virtual_address, &translated) != 0 ||
        translated != 0xfeedfacefeedfaceull)
        return 0;

    if (!page_table_detached_unlink_child(pd, i2, pt) ||
        !page_table_detached_unlink_child(pdpt, i3, pd) ||
        !page_table_detached_unlink_child(root, i4, pdpt) ||
        !page_table_page_release(pt) ||
        !page_table_page_release(pd) ||
        !page_table_page_release(pdpt) ||
        !page_table_page_release(root) ||
        !physical_page_free(data) ||
        physical_pages_allocated != allocated_before ||
        !physical_memory_accounting_valid())
        return 0;

    return 1;
}

static int page_table_detached_2m_translation_validation_test(void)
{
    const uint32_t allocated_before = physical_pages_allocated;
    const uint64_t root = page_table_page_allocate();
    const uint64_t pdpt = page_table_page_allocate();
    const uint64_t pd = page_table_page_allocate();
    const uint64_t virtual_address = 0x00612345ull;
    const uint64_t physical_base = 0x02000000ull;
    const uint32_t i4 = (uint32_t)((virtual_address >> 39u) & 0x1ffu);
    const uint32_t i3 = (uint32_t)((virtual_address >> 30u) & 0x1ffu);
    const uint32_t i2 = (uint32_t)((virtual_address >> 21u) & 0x1ffu);
    uint64_t translated = 0xfeedfacefeedfaceull;
    uint64_t effective_flags = 0xfeedfacefeedfaceull;

    if (root == 0u || pdpt == 0u || pd == 0u ||
        !page_table_detached_link_child(root, i4, pdpt,
                                        PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER) ||
        !page_table_detached_link_child(pdpt, i3, pd,
                                        PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER))
        return 0;

    volatile uint64_t *pd_table = (volatile uint64_t *)(uintptr_t)pd;
    const uint64_t huge_flags = PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE |
                                PAGE_ENTRY_USER | PAGE_ENTRY_LARGE;
    pd_table[i2] = physical_base | huge_flags;
    if (page_table_translate_access_from_root(root, virtual_address, &translated,
                                              &effective_flags) != 1 ||
        translated != (physical_base | (virtual_address & 0x1fffffull)) ||
        effective_flags != (PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER))
        return 0;

    /* A read-only ancestor must restrict the huge-page leaf's effective access. */
    volatile uint64_t *root_table = (volatile uint64_t *)(uintptr_t)root;
    root_table[i4] &= ~PAGE_ENTRY_WRITABLE;
    effective_flags = 0xfeedfacefeedfaceull;
    if (page_table_translate_access_from_root(root, virtual_address, &translated,
                                              &effective_flags) != 1 ||
        effective_flags != (PAGE_ENTRY_PRESENT | PAGE_ENTRY_USER)) return 0;
    root_table[i4] |= PAGE_ENTRY_WRITABLE;

    /* Reserved alignment bits in a 2 MiB PDE must be rejected. */
    pd_table[i2] = physical_base | huge_flags | (1ull << 13u);
    translated = 0xfeedfacefeedfaceull;
    if (page_table_translate_from_root(root, virtual_address, &translated) != -1 ||
        translated != 0xfeedfacefeedfaceull) return 0;

    /* High reserved/NX bits are rejected on a 2 MiB leaf too. */
    pd_table[i2] = physical_base | huge_flags | (1ull << 63u);
    translated = 0xfeedfacefeedfaceull;
    if (page_table_translate_from_root(root, virtual_address, &translated) != -1 ||
        translated != 0xfeedfacefeedfaceull) return 0;

    /* A 1 GiB leaf is unsupported by this bootstrap walker. */
    volatile uint64_t *pdpt_table = (volatile uint64_t *)(uintptr_t)pdpt;
    pdpt_table[i3] = physical_base | PAGE_ENTRY_PRESENT | PAGE_ENTRY_LARGE;
    translated = 0xfeedfacefeedfaceull;
    if (page_table_translate_from_root(root, virtual_address, &translated) != -1 ||
        translated != 0xfeedfacefeedfaceull) return 0;
    pdpt_table[i3] = (pd & PAGE_ENTRY_ADDRESS_MASK) |
                     PAGE_ENTRY_PRESENT | PAGE_ENTRY_WRITABLE | PAGE_ENTRY_USER;

    /* A huge-page physical base outside the managed window must be rejected. */
    pd_table[i2] = PHYSICAL_LIMIT | huge_flags;
    translated = 0xfeedfacefeedfaceull;
    if (page_table_translate_from_root(root, virtual_address, &translated) != -1 ||
        translated != 0xfeedfacefeedfaceull) return 0;

    /* A non-present huge-page entry preserves the caller's output sentinel. */
    pd_table[i2] = 0u;
    translated = 0xfeedfacefeedfaceull;
    effective_flags = 0xfeedfacefeedfaceull;
    if (page_table_translate_access_from_root(root, virtual_address, &translated,
                                              &effective_flags) != 0 ||
        translated != 0xfeedfacefeedfaceull ||
        effective_flags != 0xfeedfacefeedfaceull) return 0;

    if (!page_table_detached_unlink_child(pdpt, i3, pd) ||
        !page_table_detached_unlink_child(root, i4, pdpt) ||
        !page_table_page_release(pd) ||
        !page_table_page_release(pdpt) ||
        !page_table_page_release(root) ||
        physical_pages_allocated != allocated_before ||
        !physical_memory_accounting_valid()) return 0;

    return 1;
}

__attribute__((noreturn))
void kernel_main(uint32_t multiboot_information_address)
{
    serial_initialize();
    exception_idt_initialize();
    serial_write_string("MSM_OS_X86_64_EXCEPTION_IDT_READY\n");
    serial_write_string("MSM OS x86-64: kernel native aktif.\n");
    serial_write_string("MSM_OS_X86_64_MB2_VALIDATE_BEGIN\n");

    if (!multiboot2_information_valid(multiboot_information_address)) {
        serial_write_string("MSM_OS_X86_64_MEMORY_MAP_FAIL\n");
        qemu_debug_exit(0x11u);
        for (;;) {
            __asm__ volatile ("cli; hlt");
        }
    }

    serial_write_string("MSM_OS_X86_64_MEMORY_MAP_OK\n");
    serial_write_string("MSM_OS_X86_64_PMM_INIT_BEGIN\n");
    physical_memory_initialize(multiboot_information_address);
    serial_write_string("MSM_OS_X86_64_PMM_INIT_DONE\n");

    if (!virtual_memory_address_validation_test()) {
        serial_write_string("MSM_OS_X86_64_VMM_ADDRESS_FAIL\n");
        qemu_debug_exit(0x11u);
    }
    serial_write_string("MSM_OS_X86_64_VMM_ADDRESS_OK\n");

    if (!page_mapping_preflight_validation_test()) {
        serial_write_string("MSM_OS_X86_64_VMM_PREFLIGHT_FAIL\n");
        qemu_debug_exit(0x11u);
    }
    serial_write_string("MSM_OS_X86_64_VMM_PREFLIGHT_OK\n");

    if (!page_table_leaf_entry_validation_test()) {
        serial_write_string("MSM_OS_X86_64_VMM_ENTRY_FAIL\n");
        qemu_debug_exit(0x11u);
    }
    serial_write_string("MSM_OS_X86_64_VMM_ENTRY_OK\n");

    if (!page_table_walk_validation_test()) {
        serial_write_string("MSM_OS_X86_64_VMM_WALK_FAIL\n");
        qemu_debug_exit(0x11u);
    }
    serial_write_string("MSM_OS_X86_64_VMM_WALK_OK\n");

    const uint64_t page_a = physical_page_allocate();
    const uint64_t page_b = physical_page_allocate();
    const uint64_t page_c = physical_page_allocate();

    if (page_a < FIRST_ALLOCATABLE_ADDRESS ||
        page_b < FIRST_ALLOCATABLE_ADDRESS ||
        page_c < FIRST_ALLOCATABLE_ADDRESS ||
        page_a >= PHYSICAL_LIMIT ||
        page_b >= PHYSICAL_LIMIT ||
        page_c >= PHYSICAL_LIMIT ||
        page_a == page_b || page_a == page_c || page_b == page_c ||
        (page_a & (PAGE_SIZE - 1u)) != 0u ||
        (page_b & (PAGE_SIZE - 1u)) != 0u ||
        (page_c & (PAGE_SIZE - 1u)) != 0u ||
        physical_pages_allocated != 3u ||
        physical_pages_available == 0u ||
        !physical_memory_accounting_valid()) {
        serial_write_string("MSM_OS_X86_64_PMM_FAIL\n");
        qemu_debug_exit(0x11u);
        for (;;) {
            __asm__ volatile ("cli; hlt");
        }
    }

    const uint32_t available_before_release = physical_pages_available;
    if (!physical_page_free(page_b) || physical_pages_allocated != 2u ||
        physical_pages_available != available_before_release + 1u ||
        physical_page_free(page_b) ||
        physical_page_free(0x00080000ull) ||
        physical_page_free(page_a + 1u)) {
        serial_write_string("MSM_OS_X86_64_PMM_FREE_FAIL\n");
        qemu_debug_exit(0x11u);
    }
    const uint64_t page_d = physical_page_allocate();
    if (page_d == 0u || page_d == page_a || page_d == page_c ||
        physical_pages_allocated != 3u ||
        physical_pages_available != available_before_release ||
        !physical_memory_accounting_valid()) {
        serial_write_string("MSM_OS_X86_64_PMM_FREE_FAIL\n");
        qemu_debug_exit(0x11u);
    }
    serial_write_string("MSM_OS_X86_64_PMM_FREE_OK\n");

    if (!page_table_page_allocator_validation_test()) {
        serial_write_string("MSM_OS_X86_64_PAGE_TABLE_ALLOC_FAIL\n");
        qemu_debug_exit(0x11u);
    }
    serial_write_string("MSM_OS_X86_64_PAGE_TABLE_ALLOC_OK\n");
    if (!page_table_address_space_transaction_adoption_validation_test()) {
        serial_write_string("MSM_OS_X86_64_ADDRESS_SPACE_ADOPT_FAIL\n");
        qemu_debug_exit(0x11u);
    }
    serial_write_string("MSM_OS_X86_64_ADDRESS_SPACE_ADOPT_OK\n");
    if (!page_table_address_space_split_adoption_validation_test()) {
        serial_write_string("MSM_OS_X86_64_ADDRESS_SPACE_SPLIT_ADOPT_FAIL\\n");
        qemu_debug_exit(0x11u);
    }
    serial_write_string("MSM_OS_X86_64_ADDRESS_SPACE_SPLIT_ADOPT_OK\\n");
    if (!page_table_address_space_lifecycle_validation_test()) {
        serial_write_string("MSM_OS_X86_64_ADDRESS_SPACE_FAIL\n");
        qemu_debug_exit(0x11u);
    }
    serial_write_string("MSM_OS_X86_64_ADDRESS_SPACE_OK\n");

    if (!page_table_transaction_validation_test()) {
        serial_write_string("MSM_OS_X86_64_VMM_TXN_JOURNAL_FAIL\n");
        qemu_debug_exit(0x11u);
    }
    serial_write_string("MSM_OS_X86_64_VMM_TXN_JOURNAL_OK\n");

    if (!page_table_detached_4k_translation_validation_test()) {
        serial_write_string("MSM_OS_X86_64_VMM_DETACHED_4K_FAIL\n");
        qemu_debug_exit(0x11u);
    }
    serial_write_string("MSM_OS_X86_64_VMM_DETACHED_4K_OK\n");

    if (!page_table_detached_2m_translation_validation_test()) {
        serial_write_string("MSM_OS_X86_64_VMM_DETACHED_2M_FAIL\n");
        qemu_debug_exit(0x11u);
    }
    serial_write_string("MSM_OS_X86_64_VMM_DETACHED_2M_OK\n");
    serial_write_string("MSM_OS_X86_64_PMM_ACCOUNTING_OK\n");
    serial_write_string("MSM_OS_X86_64_PMM_OK\n");
    serial_write_string("MSM_OS_X86_64_BOOT_OK\n");
    qemu_debug_exit(0x10u);

    for (;;) {
        __asm__ volatile ("cli; hlt");
    }
}
