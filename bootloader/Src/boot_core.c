#include "boot_core.h"
#include "flash_driver.h"
#include <stddef.h>
uint32_t crc32(const uint8_t *data, uint32_t len)
{
    uint32_t crc = 0xFFFFFFFFU;
    while (len--) {
        crc ^= *data++;
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1U) ? 0xEDB88320U : 0U);
    }
    return ~crc;
}

uint32_t read_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1]<<8) |
           ((uint32_t)p[2]<<16) | ((uint32_t)p[3]<<24);
}

static bool meta_valid(const boot_meta_t *m)
{
    return m->magic == META_MAGIC && m->active_slot <= 1U &&
           m->slot_a_state == SLOT_CONFIRMED &&
           m->slot_a_size >= 8U && m->slot_a_size <= SLOT_A_SIZE &&
           (m->active_slot == 0U ||
            ((m->slot_b_state == SLOT_CONFIRMED || m->slot_b_state == SLOT_PENDING ||
              m->slot_b_state == SLOT_TRIED) && m->slot_b_size >= 8U &&
             m->slot_b_size <= SLOT_B_SIZE)) &&
           crc32((const uint8_t *)m, offsetof(boot_meta_t, meta_crc)) == m->meta_crc;
}

/* Pick the newer valid metadata copy using wrap-safe unsigned generation diff. */
bool meta_load(boot_meta_t *m, uint32_t *page)
{
    const boot_meta_t *a = (const boot_meta_t *)flash_view(META_ADDR);
    const boot_meta_t *b = (const boot_meta_t *)flash_view(META_BACKUP_ADDR);
    bool va = meta_valid(a), vb = meta_valid(b);
    if (!va && !vb) return false;
    uint32_t diff = vb && va ? b->generation - a->generation : 0U;
    bool use_b = vb && (!va || (diff != 0U && diff < 0x80000000U));
    *page = use_b ? META_BACKUP_ADDR : META_ADDR;
    *m = use_b ? *b : *a;
    return true;
}

bool meta_save(boot_meta_t *m, uint32_t *current_page)
{
    uint32_t dest = *current_page == META_ADDR ? META_BACKUP_ADDR : META_ADDR;
    m->generation++;
    m->meta_crc = crc32((const uint8_t *)m, offsetof(boot_meta_t, meta_crc));
    if (!flash_unlock()) return false;
    bool ok = flash_erase_page(PAGE_OF(dest));
    const uint8_t *bytes = (const uint8_t *)m;
    for (uint32_t i = 0; ok && i < sizeof(*m); i += 8U)
        ok = flash_write(dest + i, bytes + i);
    flash_lock();
    if (!ok || !meta_valid((const boot_meta_t *)flash_view(dest))) return false;
    *current_page = dest;
    return true;
}

bool image_valid(uint32_t addr, uint32_t size, uint32_t max_size, uint32_t expected_crc)
{
    if (size < 8U || size > max_size) return false;
    uint32_t sp = read_u32(flash_view(addr));
    uint32_t rv = read_u32(flash_view(addr + 4U));
    uint32_t entry = rv & ~1U;
    return sp > 0x20000000U && sp <= 0x20010000U && !(sp & 7U) &&
           (rv & 1U) && entry >= addr + 8U && entry <= addr + size - 2U &&
           crc32(flash_view(addr), size) == expected_crc;
}


bool boot_confirm(uint32_t running_base)
{
    boot_meta_t m;
    uint32_t page;
    if (running_base != SLOT_B_ADDR || !meta_load(&m, &page) || m.active_slot != 1U)
        return false;
    if (m.slot_b_state == SLOT_CONFIRMED) return true;
    if (m.slot_b_state != SLOT_TRIED) return false;
    m.slot_b_state = SLOT_CONFIRMED;
    return meta_save(&m, &page);
}

uint32_t boot_select(void)
{
    boot_meta_t m;
    uint32_t page;
    if (meta_load(&m, &page)) {
        if (m.active_slot == 1U &&
            image_valid(SLOT_B_ADDR, m.slot_b_size, SLOT_B_SIZE, m.slot_b_crc)) {
            if (m.slot_b_state == SLOT_CONFIRMED) return SLOT_B_ADDR;
            if (m.slot_b_state == SLOT_PENDING) {
                m.slot_b_state = SLOT_TRIED;
                if (meta_save(&m, &page)) return SLOT_B_ADDR;
            }
        }
        if (image_valid(SLOT_A_ADDR, m.slot_a_size, SLOT_A_SIZE, m.slot_a_crc))
            return SLOT_A_ADDR;
    }

    return 0U;
}
