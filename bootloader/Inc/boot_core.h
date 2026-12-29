#ifndef BOOT_CORE_H
#define BOOT_CORE_H
#include "boot_meta.h"
#include <stdbool.h>

uint32_t crc32(const uint8_t *data, uint32_t length);
uint32_t read_u32(const uint8_t *bytes);
bool meta_load(boot_meta_t *meta, uint32_t *page);
bool meta_save(boot_meta_t *meta, uint32_t *page);
bool image_valid(uint32_t address, uint32_t size, uint32_t capacity, uint32_t checksum);
bool boot_confirm(uint32_t running_base);
uint32_t boot_select(void);
#endif
