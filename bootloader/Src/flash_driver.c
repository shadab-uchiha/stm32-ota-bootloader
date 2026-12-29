#include "stm32l4xx.h"
#include "flash_driver.h"
#include "boot_core.h"
#define CLOCK_HZ 4000000U
#define FLASH_ERRORS (FLASH_SR_OPERR | FLASH_SR_PROGERR | FLASH_SR_WRPERR | \
                      FLASH_SR_PGAERR | FLASH_SR_SIZERR | FLASH_SR_PGSERR | \
                      FLASH_SR_MISERR | FLASH_SR_FASTERR | FLASH_SR_RDERR | FLASH_SR_OPTVERR)

static bool expired(uint32_t start, uint32_t ms)
{
    return (uint32_t)(DWT->CYCCNT - start) >= ms * (CLOCK_HZ / 1000U);
}

static bool flash_wait(void)
{
    uint32_t start = DWT->CYCCNT;
    while (FLASH->SR & FLASH_SR_BSY)
        if (expired(start, 1000U)) return false;
    return true;
}

bool flash_unlock(void)
{
    if (FLASH->CR & FLASH_CR_LOCK) {
        FLASH->KEYR = 0x45670123U;
        FLASH->KEYR = 0xCDEF89ABU;
    }
    return !(FLASH->CR & FLASH_CR_LOCK);
}

bool flash_erase_page(uint32_t page)
{
    if ((page != PAGE_OF(META_ADDR) && page < PAGE_OF(SLOT_B_ADDR)) || page > PAGE_OF(META_BACKUP_ADDR) || !flash_wait()) return false;
    FLASH->SR = FLASH_ERRORS | FLASH_SR_EOP;
    FLASH->CR = (FLASH->CR & ~(FLASH_CR_PNB_Msk | FLASH_CR_PG | FLASH_CR_MER1))
                | FLASH_CR_PER | (page << FLASH_CR_PNB_Pos);
    FLASH->CR |= FLASH_CR_STRT;
    bool ok = flash_wait() && !(FLASH->SR & FLASH_ERRORS);
    FLASH->CR &= ~FLASH_CR_PER;
    return ok;
}

/* STM32L4 flash is programmed in 8-byte double-words; write both halves,
 * wait for completion, check error flags, and verify by readback. */
bool flash_write(uint32_t addr, const uint8_t data[8])
{
    if (!((addr >= META_ADDR && addr < SLOT_A_ADDR) ||
          (addr >= SLOT_B_ADDR && addr < META_BACKUP_ADDR + FLASH_PAGE_SZ)) || (addr & 7U) || !flash_wait()) return false;
    FLASH->SR = FLASH_ERRORS | FLASH_SR_EOP;
    FLASH->CR |= FLASH_CR_PG;
    *(volatile uint32_t *)addr = read_u32(data);
    __ISB();
    *(volatile uint32_t *)(addr + 4U) = read_u32(data + 4);
    __DSB();
    bool ok = flash_wait() && !(FLASH->SR & FLASH_ERRORS);
    FLASH->CR &= ~FLASH_CR_PG;
    return ok && *(volatile uint32_t *)addr == read_u32(data) &&
           *(volatile uint32_t *)(addr + 4U) == read_u32(data + 4);
}


void flash_lock(void) { FLASH->CR |= FLASH_CR_LOCK; }
const uint8_t *flash_view(uint32_t address) { return (const uint8_t *)address; }
