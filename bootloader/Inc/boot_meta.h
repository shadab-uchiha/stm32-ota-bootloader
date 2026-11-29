#ifndef BOOT_META_H
#define BOOT_META_H
#include <stdint.h>

#define META_MAGIC      0xB00710ADUL
#define META_ADDR       0x08006000UL
#define SLOT_A_ADDR     0x08006800UL
#define SLOT_B_ADDR     0x08023000UL
#define FLASH_PAGE_SZ   0x800UL
#define MAX_BOOT_TRIES  3U
#define PAGE_OF(addr)   (((addr) - 0x08000000UL) / FLASH_PAGE_SZ)

enum { SLOT_INVALID = 0x00, SLOT_PENDING = 0x01,
       SLOT_CONFIRMED = 0x02, SLOT_EMPTY = 0xFF };

typedef struct __attribute__((aligned(8))) {
    uint32_t magic, active_slot;
    uint32_t slot_a_size, slot_a_crc, slot_a_state;
    uint32_t slot_b_size, slot_b_crc, slot_b_state;
    uint32_t boot_attempts, meta_crc;   // meta_crc covers the 9 words above
} boot_meta_t;
#endif
