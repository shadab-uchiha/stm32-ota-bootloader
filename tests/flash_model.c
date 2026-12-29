#include "flash_driver.h"
#include "update.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* Keep physical flash across resets. Fault index counts erases and doublewords. */
static _Alignas(8) uint8_t memory[256U * 1024U];
static uint8_t programmed[sizeof(memory) / 8U];
static bool locked, tear;
static int operations, fail_at;
static update_session_t session;

const uint8_t *flash_view(uint32_t address)
{
    assert(address >= FLASH_BASE_ADDR && address - FLASH_BASE_ADDR < sizeof(memory));
    return memory + (address - FLASH_BASE_ADDR);
}

void model_reset(void)
{
    locked = true;
    tear = false;
    memset(&session, 0, sizeof(session));
    operations = 0;
    fail_at = -1;
}

void model_init(void)
{
    memset(memory, 0xff, sizeof(memory));
    memset(programmed, 0, sizeof(programmed));
    model_reset();
}

void model_seed(uint32_t address, const void *bytes, unsigned length)
{
    size_t offset = (size_t)((uint64_t)address - FLASH_BASE_ADDR);
    if (address < FLASH_BASE_ADDR || (uint64_t)address + length > FLASH_BASE_ADDR + sizeof(memory)) abort();
    memcpy(memory + offset, bytes, length);
    if (length) memset(programmed + offset / 8, 1, (offset % 8 + length + 7) / 8);
}

bool flash_unlock(void) { locked = false; return true; }
void flash_lock(void) { locked = true; }

bool flash_erase_page(uint32_t page)
{
    assert(!locked && page < 128U);
    assert(page == PAGE_OF(META_ADDR) || page >= PAGE_OF(SLOT_B_ADDR));
    if (operations++ == fail_at) return false;
    memset(memory + page * FLASH_PAGE_SZ, 0xff, FLASH_PAGE_SZ);
    memset(programmed + page * FLASH_PAGE_SZ / 8, 0, FLASH_PAGE_SZ / 8);
    return true;
}

bool flash_write(uint32_t address, const uint8_t bytes[8])
{
    size_t offset = (size_t)((uint64_t)address - FLASH_BASE_ADDR);
    if (!bytes || locked || address < FLASH_BASE_ADDR || offset > sizeof(memory) - 8U || (offset & 7U)) abort();
    assert((address >= META_ADDR && address < SLOT_A_ADDR) || address >= SLOT_B_ADDR);
    if (programmed[offset / 8]) return false;
    if (operations++ == fail_at) {
        if (tear) {
            memcpy(&memory[offset], bytes, 4);
            programmed[offset / 8] = 1;
        }
        return false;
    }
    memcpy(&memory[offset], bytes, 8);
    programmed[offset / 8] = 1;
    return memcmp(flash_view(address), bytes, 8) == 0;
}

void model_tear(void) { tear = true; }
int model_ops(void) { return operations; }
void model_fail(int index) { fail_at = index; }
int model_begin(void) { return update_begin(&session); }
int model_frame(const uint8_t *frame, uint16_t len) { return update_frame(&session, frame, len); }
