#include "cambot_idx.h"

#include <string.h>

typedef struct __attribute__((packed)) {
    uint64_t t_ms;
    uint32_t offset;
    uint32_t length;
    uint16_t motion_milli;
} cambot_idx_rec;

int cambot_idx_encode(uint8_t *dst, size_t cap, uint64_t t_ms, uint32_t offset, uint32_t length,
                       uint16_t motion_milli) {
    cambot_idx_rec record;
    if (cap < CAMBOT_IDX_SIZE || sizeof(cambot_idx_rec) != CAMBOT_IDX_SIZE) {
        return -1;
    }
    record.t_ms = t_ms;
    record.offset = offset;
    record.length = length;
    record.motion_milli = motion_milli;
    memcpy(dst, &record, CAMBOT_IDX_SIZE);
    return CAMBOT_IDX_SIZE;
}

int cambot_idx_decode(const uint8_t *src, size_t length, cambot_idx_rec *out) {
    if (length < CAMBOT_IDX_SIZE || out == NULL) {
        return -1;
    }
    memcpy(out, src, CAMBOT_IDX_SIZE);
    return CAMBOT_IDX_SIZE;
}

uint64_t cambot_idx_undated(uint64_t boot_ms) {
    return CAMBOT_IDX_UNDATED | (boot_ms & ~CAMBOT_IDX_UNDATED);
}

bool cambot_idx_dated(uint64_t t_ms) {
    return t_ms != 0 && (t_ms & CAMBOT_IDX_UNDATED) == 0;
}

size_t cambot_idx_redate(uint8_t *buf, size_t len, int64_t offset_ms) {
    size_t changed = 0;
    if (!buf) {
        return 0;
    }
    for (size_t at = 0; at + CAMBOT_IDX_SIZE <= len; at += CAMBOT_IDX_SIZE) {
        uint64_t t_ms;
        memcpy(&t_ms, buf + at, sizeof t_ms);
        if ((t_ms & CAMBOT_IDX_UNDATED) == 0) {
            continue;
        }
        int64_t boot_ms = (int64_t)(t_ms & ~CAMBOT_IDX_UNDATED);
        int64_t dated = boot_ms + offset_ms;
        if (dated <= 0) {
            continue;
        }
        t_ms = (uint64_t)dated;
        memcpy(buf + at, &t_ms, sizeof t_ms);
        changed++;
    }
    return changed;
}
