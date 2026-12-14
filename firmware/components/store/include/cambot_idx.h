#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CAMBOT_IDX_SIZE 18

/* t_ms of a frame recorded before the clock was set: milliseconds since boot
 * with the top bit set. Older firmware wrote 0 instead. Readers skip both
 * until the frame is re-dated (cambot_idx_redate). */
#define CAMBOT_IDX_UNDATED (1ULL << 63)

int cambot_idx_encode(uint8_t *dst, size_t cap, uint64_t t_ms, uint32_t offset, uint32_t length,
                       uint16_t motion_milli);

/* The t_ms to store for a frame taken boot_ms after boot, clock unset. */
uint64_t cambot_idx_undated(uint64_t boot_ms);

/* True when t_ms is a real Unix time in ms (not 0, not undated). */
bool cambot_idx_dated(uint64_t t_ms);

/* Re-date whole records in buf (len bytes; a partial tail is left alone):
 * every undated t_ms becomes boot_ms + offset_ms, where offset_ms is Unix ms
 * minus ms since boot. Dated records and zeros are left alone. Returns the
 * number of records changed. */
size_t cambot_idx_redate(uint8_t *buf, size_t len, int64_t offset_ms);
