#ifndef FLASH_DRIVER_H
#define FLASH_DRIVER_H
#include "boot_meta.h"
#include <stdbool.h>

const uint8_t *flash_view(uint32_t address);
bool flash_unlock(void);
void flash_lock(void);
bool flash_erase_page(uint32_t page);
bool flash_write(uint32_t address, const uint8_t data[8]);
#endif
