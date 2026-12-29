#ifndef BOOT_META_H
#define BOOT_META_H

#include <stdint.h>

#define META_MAGIC       0xB00710ADUL
#define FLASH_BASE_ADDR  0x08000000UL
#define FLASH_PAGE_SZ    0x800UL
#define META_ADDR        0x08006000UL
#define SLOT_A_ADDR      0x08006800UL
#define SLOT_B_ADDR      0x08023000UL
#define META_BACKUP_ADDR 0x0803F800UL
#define SLOT_A_SIZE      (SLOT_B_ADDR - SLOT_A_ADDR)
#define SLOT_B_SIZE      (META_BACKUP_ADDR - SLOT_B_ADDR)
#define PAGE_OF(addr)    (((addr) - FLASH_BASE_ADDR) / FLASH_PAGE_SZ)

enum { SLOT_INVALID = 0, SLOT_PENDING = 1, SLOT_TRIED = 3, SLOT_CONFIRMED = 2, SLOT_EMPTY = 0xFF };

typedef struct __attribute__((aligned(8))) {
    uint32_t magic, active_slot;
    uint32_t slot_a_size, slot_a_crc, slot_a_state;
    uint32_t slot_b_size, slot_b_crc, slot_b_state;
    uint32_t generation, meta_crc;
} boot_meta_t;

_Static_assert(sizeof(boot_meta_t) == 40, "Metadata format changed");

#endif

