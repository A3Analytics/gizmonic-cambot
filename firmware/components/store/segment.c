#define _POSIX_C_SOURCE 200809L /* truncate under -std=c11 on the host */

#include "cambot_segment.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cambot_idx.h"

/* 0 for an absent file, -1 on error. */
static long size_of(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) {
        return errno == ENOENT ? 0 : -1;
    }
    return (long)st.st_size;
}

bool cambot_segment_repair(const char *mjpg, const char *idx, cambot_segment_repair_t *report) {
    memset(report, 0, sizeof *report);
    long data = size_of(mjpg);
    long size = size_of(idx);
    if (data < 0 || size < 0) {
        return false;
    }
    if (size == 0) {
        return true;
    }
    FILE *file = fopen(idx, "rb");
    if (!file) {
        return false;
    }
    long records = size / CAMBOT_IDX_SIZE;
    long keep = records;
    bool ok = true;
    /* Offsets only go up, so the first record that fits ends the search. */
    while (keep > 0) {
        uint8_t raw[CAMBOT_IDX_SIZE];
        uint32_t offset, length;
        if (fseek(file, (keep - 1) * CAMBOT_IDX_SIZE, SEEK_SET) != 0 || fread(raw, 1, sizeof raw, file) != sizeof raw) {
            ok = false;
            break;
        }
        memcpy(&offset, raw + 8, sizeof offset);
        memcpy(&length, raw + 12, sizeof length);
        if ((uint64_t)offset + length <= (uint64_t)data) {
            break;
        }
        keep--;
    }
    fclose(file);
    if (!ok) {
        return false;
    }
    report->records = (uint32_t)keep;
    report->dropped = (uint32_t)(records - keep);
    report->torn_bytes = (uint32_t)(size % CAMBOT_IDX_SIZE);
    return keep * CAMBOT_IDX_SIZE == size || truncate(idx, (off_t)(keep * CAMBOT_IDX_SIZE)) == 0;
}
