#ifndef UPDATE_H
#define UPDATE_H
#include "boot_core.h"
#define CMD_START 1U
#define CMD_DATA 2U
#define CMD_END 3U
#define CHUNK_SIZE 256U
#define MAX_PAYLOAD (CHUNK_SIZE + 4U)
typedef struct {
    boot_meta_t m;
    bool trial;
    uint32_t page, size, image_crc, received;
} update_session_t;
enum update_result { UPDATE_ACK, UPDATE_REJECT, UPDATE_ABORT, UPDATE_COMMITTED };
bool update_begin(update_session_t *session);
enum update_result update_frame(update_session_t *session, const uint8_t *frame, uint16_t len);
#endif
