#include "update.h"
#include "flash_driver.h"
#include <string.h>

bool update_begin(update_session_t *session)
{
    memset(session, 0, sizeof(*session));
    return meta_load(&session->m, &session->page) &&
           image_valid(SLOT_A_ADDR, session->m.slot_a_size, SLOT_A_SIZE, session->m.slot_a_crc);
}

enum update_result update_frame(update_session_t *session, const uint8_t *frame, uint16_t len)
{
    uint8_t dword[8];
    if (len > MAX_PAYLOAD) return UPDATE_REJECT;
    if (frame[0] == CMD_START && (len == 8U || (len == 9U && frame[11] == 1U))) {
        uint32_t requested = read_u32(frame + 3);
        uint32_t checksum = read_u32(frame + 7);
        if (requested < 8U || requested > SLOT_B_SIZE) {
            return UPDATE_REJECT;
        }
        if (session->size) {
            return session->received == 0 && session->size == requested && session->image_crc == checksum &&
                   session->trial == (len == 9U) ? UPDATE_ACK : UPDATE_REJECT;
        }
        session->m.active_slot = 0;
        session->m.slot_b_state = SLOT_INVALID;
        session->m.slot_b_size = session->m.slot_b_crc = 0;
        if (!meta_save(&session->m, &session->page) || !flash_unlock()) {
            return UPDATE_ABORT;
        }
        bool ok = true;
        uint32_t last = PAGE_OF(SLOT_B_ADDR + requested - 1U);
        for (uint32_t p = PAGE_OF(SLOT_B_ADDR); ok && p <= last; p++)
            ok = flash_erase_page(p);
        flash_lock();
        if (!ok) { return UPDATE_ABORT; }
        session->trial = len == 9U;
        session->size = requested;
        session->image_crc = checksum;
        return UPDATE_ACK;
    } else if (frame[0] == CMD_DATA && session->size && len > 4U) {
        uint32_t offset = read_u32(frame + 3);
        uint32_t count = len - 4U;
        if (offset > session->size || count > session->size - offset || (offset & 7U) ||
            ((count & 7U) && offset + count != session->size)) {
            return UPDATE_REJECT;
        }
        if (offset < session->received) {
            bool same = count <= session->received - offset &&
                        memcmp(flash_view(SLOT_B_ADDR + offset), frame + 7, count) == 0;
            return same ? UPDATE_ACK : UPDATE_REJECT;
        }
        if (offset != session->received || !flash_unlock()) {
            return UPDATE_REJECT;
        }
        bool ok = true;
        for (uint32_t i = 0; i < count && ok; i += 8U) {
            memset(dword, 0xFF, sizeof(dword));
            uint32_t n = count - i < 8U ? count - i : 8U;
            memcpy(dword, frame + 7 + i, n);
            ok = flash_write(SLOT_B_ADDR + offset + i, dword);
        }
        flash_lock();
        if (!ok) { return UPDATE_ABORT; }
        session->received += count;
        return UPDATE_ACK;
    } else if (frame[0] == CMD_END && len == 0 && session->size && session->received == session->size) {
        if (!image_valid(SLOT_B_ADDR, session->size, SLOT_B_SIZE, session->image_crc)) {
            return UPDATE_ABORT;
        }
        session->m.active_slot = 1;
        session->m.slot_b_size = session->size;
        session->m.slot_b_crc = session->image_crc;
        session->m.slot_b_state = session->trial ? SLOT_PENDING : SLOT_CONFIRMED;
        if (!meta_save(&session->m, &session->page)) { return UPDATE_ABORT; }
        return UPDATE_COMMITTED;
    } else {
        return UPDATE_REJECT;
    }
}
