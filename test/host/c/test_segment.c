/* Cuts a minute's files at every length a restart could leave, repairs them,
 * records more, and checks that every frame found is the picture written. */
#define _POSIX_C_SOURCE 200809L

#include "cambot_footage.h"
#include "cambot_idx.h"
#include "cambot_segment.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define S 1000ULL
/* 2026-12-14T15:53:00Z */
#define T0 (1797263580ULL * S)
#define DIR_PATH "rec/2026-12-14/15"
#define MJPG DIR_PATH "/2026-12-14T15-53-00Z.mjpg"
#define IDX DIR_PATH "/2026-12-14T15-53-00Z.idx"
#define BEFORE 4
#define AFTER 3

static uint32_t length_of(int n) {
    return 20 + (uint32_t)n * 3;
}

static long size_of(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 ? (long)st.st_size : -1;
}

/* Frame n: n seconds into the minute, filled with its own number. */
static void record(int n) {
    uint8_t jpeg[64], raw[CAMBOT_IDX_SIZE];
    FILE *mjpg = fopen(MJPG, "ab"), *idx = fopen(IDX, "ab");
    assert(mjpg && idx);
    assert(fseek(mjpg, 0, SEEK_END) == 0);
    uint32_t offset = (uint32_t)ftell(mjpg);
    memset(jpeg, 'a' + n, sizeof jpeg);
    assert(fwrite(jpeg, 1, length_of(n), mjpg) == length_of(n));
    cambot_idx_encode(raw, sizeof raw, T0 + (uint64_t)n * S, offset, length_of(n), 0);
    assert(fwrite(raw, 1, sizeof raw, idx) == sizeof raw);
    fclose(mjpg);
    fclose(idx);
}

static unsigned found; /* bit n: frame n was found */

static bool check_frame(const cambot_footage_frame_t *frame, void *ctx) {
    (void)ctx;
    int n = (int)((frame->t_ms - T0) / S);
    uint8_t jpeg[64];
    assert(n >= 0 && n < BEFORE + AFTER && !(found & (1u << n)));
    assert(frame->length == length_of(n));
    FILE *file = fopen(frame->mjpg, "rb");
    assert(file && fseek(file, (long)frame->offset, SEEK_SET) == 0);
    assert(fread(jpeg, 1, frame->length, file) == frame->length);
    fclose(file);
    for (uint32_t i = 0; i < frame->length; i++) {
        assert(jpeg[i] == 'a' + n);
    }
    found |= 1u << n;
    return true;
}

int main(void) {
    const char *card = getenv("CAMBOT_TEST_CARD");
    cambot_segment_repair_t report;
    assert(card && chdir(card) == 0);
    mkdir("rec", 0775);
    mkdir("rec/2026-12-14", 0775);
    mkdir(DIR_PATH, 0775);

    /* A new minute: no files, and none made. */
    assert(cambot_segment_repair(MJPG, IDX, &report));
    assert(report.records == 0 && report.dropped == 0 && report.torn_bytes == 0 && size_of(IDX) == -1);

    uint32_t ends[BEFORE + 1] = {0};
    for (int n = 0; n < BEFORE; n++) {
        ends[n + 1] = ends[n] + length_of(n);
    }
    for (long data = 0; data <= (long)ends[BEFORE]; data++) {
        for (long index = 0; index <= BEFORE * CAMBOT_IDX_SIZE; index++) {
            unlink(MJPG);
            unlink(IDX);
            for (int n = 0; n < BEFORE; n++) {
                record(n);
            }
            assert(truncate(MJPG, data) == 0 && truncate(IDX, index) == 0);
            int whole = (int)(index / CAMBOT_IDX_SIZE), keep = whole;
            while (keep > 0 && (long)ends[keep] > data) {
                keep--;
            }
            assert(cambot_segment_repair(MJPG, IDX, &report));
            assert((int)report.records == keep && (int)report.dropped == whole - keep);
            assert((long)report.torn_bytes == index % CAMBOT_IDX_SIZE);
            assert(size_of(IDX) == keep * CAMBOT_IDX_SIZE && size_of(MJPG) == data);
            /* Nothing left to do the second time. */
            assert(cambot_segment_repair(MJPG, IDX, &report) && report.dropped == 0 && report.torn_bytes == 0);

            for (int n = BEFORE; n < BEFORE + AFTER; n++) {
                record(n);
            }
            cambot_footage_report_t footage;
            found = 0;
            cambot_footage_each("rec", T0, T0 + 59 * S, check_frame, NULL, &footage);
            assert(footage.errors == 0);
            assert(found == (((1u << keep) - 1) | (((1u << AFTER) - 1) << BEFORE)));
        }
    }

    /* An index with no picture file at all. */
    unlink(MJPG);
    assert(cambot_segment_repair(MJPG, IDX, &report) && report.records == 0 && size_of(IDX) == 0);
    /* A file that cannot be read is an error, not an empty one. */
    unlink(IDX);
    assert(mkdir(IDX, 0775) == 0);
    assert(size_of(IDX) == 0 || !cambot_segment_repair(MJPG, IDX, &report));
    puts("segment ok");
    return 0;
}
