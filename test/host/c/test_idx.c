#include "cambot_idx.h"

#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(x)                                                    \
    do {                                                            \
        if (!(x)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); \
            failures++;                                             \
        }                                                           \
    } while (0)

static uint64_t t_at(const uint8_t *buf, int record) {
    uint64_t t;
    memcpy(&t, buf + record * CAMBOT_IDX_SIZE, sizeof t);
    return t;
}

int main(void) {
    uint8_t encoded[32];
    const uint8_t expect[] = {0xe8, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00,
                              0x03, 0x00, 0x00, 0x00, 0x04, 0x00};
    int length = cambot_idx_encode(encoded, sizeof encoded, 1000, 2, 3, 4);
    CHECK(length == CAMBOT_IDX_SIZE);
    CHECK(memcmp(encoded, expect, sizeof expect) == 0);

    /* Undated frames: top bit set, readers skip them, re-dating fixes them. */
    CHECK(!cambot_idx_dated(0));
    CHECK(!cambot_idx_dated(cambot_idx_undated(5000)));
    CHECK(cambot_idx_dated(1765700000000ULL));
    CHECK(cambot_idx_undated(5000) == (CAMBOT_IDX_UNDATED | 5000));

    uint8_t seg[4 * CAMBOT_IDX_SIZE + 5];
    memset(seg, 0xaa, sizeof seg);
    cambot_idx_encode(seg, CAMBOT_IDX_SIZE, cambot_idx_undated(1200), 0, 10, 1);
    cambot_idx_encode(seg + CAMBOT_IDX_SIZE, CAMBOT_IDX_SIZE, 0, 10, 10, 2);        /* old firmware */
    cambot_idx_encode(seg + 2 * CAMBOT_IDX_SIZE, CAMBOT_IDX_SIZE, 1765700000000ULL, 20, 10, 3); /* dated */
    cambot_idx_encode(seg + 3 * CAMBOT_IDX_SIZE, CAMBOT_IDX_SIZE, cambot_idx_undated(1400), 30, 10, 4);
    const int64_t offset = 1765699990000LL;
    CHECK(cambot_idx_redate(seg, sizeof seg, offset) == 2);
    CHECK(t_at(seg, 0) == 1765699991200ULL);
    CHECK(t_at(seg, 1) == 0);
    CHECK(t_at(seg, 2) == 1765700000000ULL);
    CHECK(t_at(seg, 3) == 1765699991400ULL);
    CHECK(seg[sizeof seg - 1] == 0xaa); /* partial tail untouched */
    /* The rest of each record is untouched. */
    uint32_t off;
    memcpy(&off, seg + 3 * CAMBOT_IDX_SIZE + 8, 4);
    CHECK(off == 30);
    /* Running it again changes nothing. */
    CHECK(cambot_idx_redate(seg, sizeof seg, offset) == 0);
    CHECK(cambot_idx_redate(NULL, 10, offset) == 0);
    return failures ? 1 : 0;
}
