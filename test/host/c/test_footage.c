/* Builds a small card in $CAMBOT_TEST_CARD and checks which frames a time finds. */
#define _POSIX_C_SOURCE 200809L

#include "cambot_footage.h"
#include "cambot_idx.h"

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define S 1000ULL
/* 2026-12-14T15:53:00Z */
#define T0 (1797263580ULL * S)
#define MIN (60 * S)
#define HOUR (3600 * S)

static const char *rec = "rec";

static void path_of(char *dst, size_t cap, uint64_t t_ms, const char *fmt) {
    char tail[80], dir[700];
    time_t sec = (time_t)(t_ms / S);
    struct tm utc;
    gmtime_r(&sec, &utc);
    strftime(tail, sizeof tail, "%Y-%m-%d", &utc);
    snprintf(dir, sizeof dir, "%s/%s", rec, tail);
    mkdir(dir, 0775);
    strftime(tail, sizeof tail, "%Y-%m-%d/%H", &utc);
    snprintf(dir, sizeof dir, "%s/%s", rec, tail);
    mkdir(dir, 0775);
    strftime(tail, sizeof tail, fmt, &utc);
    snprintf(dst, cap, "%s/%s", dir, tail);
}

#define MINUTE_IDX "%Y-%m-%dT%H-%M-00Z.idx"
#define REDATED_IDX "%Y-%m-%dT%H-%M-%SZ-redated.idx"

static uint16_t motion_of_next;

static void add(const char *path, uint64_t t_ms, uint32_t offset, uint32_t length) {
    uint8_t raw[CAMBOT_IDX_SIZE];
    FILE *f = fopen(path, "ab");
    assert(f);
    assert(cambot_idx_encode(raw, sizeof raw, t_ms, offset, length, motion_of_next) == CAMBOT_IDX_SIZE);
    assert(fwrite(raw, 1, sizeof raw, f) == sizeof raw);
    fclose(f);
}

static void add_minute_frame(uint64_t t_ms, uint32_t offset) {
    char path[800];
    path_of(path, sizeof path, t_ms, MINUTE_IDX);
    add(path, t_ms, offset, 100);
}

static cambot_footage_frame_t frame;
static cambot_footage_report_t report;

static cambot_footage_result_t near(uint64_t when) {
    memset(&frame, 0, sizeof frame);
    return cambot_footage_nearest(rec, when, CAMBOT_FOOTAGE_NEAREST_MS, &frame, &report);
}

static int seen;
static uint64_t last_ms;
static bool sorted;
static int stop_after;

static bool count_frame(const cambot_footage_frame_t *f, void *ctx) {
    (void)ctx;
    if (f->t_ms < last_ms) {
        sorted = false;
    }
    last_ms = f->t_ms;
    seen++;
    return seen != stop_after;
}

static int each(uint64_t from, uint64_t to) {
    seen = 0;
    last_ms = 0;
    sorted = true;
    cambot_footage_each(rec, from, to, count_frame, NULL, &report);
    return seen;
}

static int pauses;

static void between(void) {
    pauses++;
}

/* On a card of its own: peak motion per minute, read from the index files. */
static void test_motion(void) {
    const char *old_rec = rec;
    rec = "rec-motion";
    mkdir(rec, 0775);
    cambot_footage_minute_t rows[CAMBOT_FOOTAGE_MOTION_MAX];
    char path[800], json[CAMBOT_FOOTAGE_ROW];
    uint64_t hour = T0 - T0 % HOUR;

    assert(cambot_footage_motion(rec, hour, hour + HOUR - 1, rows, 60, between, &report) == 0);
    assert(report.errors == 0 && pauses == 0);

    /* Three hours of video. One short movement is kept, not averaged away. */
    for (uint64_t m = 0; m < 180; m++) {
        for (uint64_t s = 0; s < 60; s += 2) {
            motion_of_next = m == 70 && s == 30 ? 40 : 1;
            add_minute_frame(hour + m * MIN + s * S, 0);
        }
    }
    assert(cambot_footage_motion(rec, hour + HOUR, hour + 2 * HOUR - 1, rows, 60, between, &report) == 60);
    assert(report.opened == 60 && report.errors == 0 && pauses == 60);
    for (int i = 0; i < 60; i++) {
        assert(rows[i].minute_ms == hour + HOUR + (uint64_t)i * MIN && rows[i].frames == 30);
        assert(rows[i].motion_max == (i == 10 ? 40 : 1));
    }
    /* Never more than cap minutes or files, whatever the range; whole minutes. */
    assert(cambot_footage_motion(rec, hour, hour + 3 * HOUR, rows, 5, NULL, &report) == 5 && report.opened == 5);
    assert(cambot_footage_motion(rec, hour + 30 * S, hour + 70 * S, rows, 60, NULL, &report) == 2);
    assert(rows[0].minute_ms == hour && rows[0].frames == 30 && rows[1].frames == 30);
    assert(cambot_footage_motion(rec, hour + MIN, hour, rows, 60, NULL, &report) == 0);
    /* A range over the hour. */
    assert(cambot_footage_motion(rec, hour + 59 * MIN, hour + 60 * MIN, rows, 60, NULL, &report) == 2);

    /* A re-dated file counts in each minute it spans, and adds to a minute
     * that also has a file of its own. */
    uint64_t lost = hour - 5 * HOUR + 50 * S;
    path_of(path, sizeof path, lost, REDATED_IDX);
    for (uint64_t s = 0; s < 80; s++) {
        motion_of_next = s == 75 ? 9 : 2;
        add(path, lost + s * S, 0, 100);
    }
    motion_of_next = 5;
    add_minute_frame(lost + 72 * S, 0);
    assert(cambot_footage_motion(rec, lost - MIN, lost + 5 * MIN, rows, 60, NULL, &report) == 3);
    assert(rows[0].frames == 10 && rows[0].motion_max == 2);
    assert(rows[1].frames == 60 && rows[1].motion_max == 2);
    assert(rows[2].frames == 11 && rows[2].motion_max == 9);

    /* An unreadable file is counted; the other minutes still come. */
    uint64_t bad = hour + 5 * HOUR;
    add_minute_frame(bad, 0);
    path_of(path, sizeof path, bad + MIN, MINUTE_IDX);
    assert(mkdir(path, 0775) == 0);
    assert(cambot_footage_motion(rec, bad, bad + 5 * MIN, rows, 60, NULL, &report) == 1 && report.errors == 1);

    cambot_footage_minute_t row = {.minute_ms = T0, .frames = 235, .motion_max = 4};
    assert(cambot_footage_minute_json(json, sizeof json, &row) > 0);
    assert(strcmp(json, "{\"minute\":\"2026-12-14T15:53:00.000Z\",\"frames\":235,\"motion_max\":0.004}") == 0);
    row.frames = UINT32_MAX;
    row.motion_max = 1000;
    assert(cambot_footage_minute_json(json, sizeof json, &row) < CAMBOT_FOOTAGE_ROW - 1 && strstr(json, ":1.000}"));
    assert(cambot_footage_minute_json(json, 20, &row) == -1);
    row = (cambot_footage_minute_t){.minute_ms = T0, .frames = 9, .motion_max = CAMBOT_FOOTAGE_MOTION_UNKNOWN};
    assert(cambot_footage_minute_json(json, sizeof json, &row) > 0);
    assert(strcmp(json, "{\"minute\":\"2026-12-14T15:53:00.000Z\",\"frames\":9}") == 0);
    motion_of_next = 0;
    rec = old_rec;
}

int main(void) {
    /* Relative, so paths are about as short as on the card. */
    const char *card = getenv("CAMBOT_TEST_CARD");
    assert(card && chdir(card) == 0);

    /* An empty card, and no rec folder at all: nothing near, not a failure. */
    assert(near(T0) == CAMBOT_FOOTAGE_NONE && report.errors == 0);
    assert(each(T0, T0 + HOUR) == 0 && report.errors == 0);
    mkdir(rec, 0775);

    /* Two full minutes, 3 frames a second, then a gap; plus hundreds of other
     * minutes that a lookup must not open. */
    for (uint64_t s = 0; s < 120; s++) {
        for (uint32_t i = 0; i < 3; i++) {
            add_minute_frame(T0 + s * S, (uint32_t)(s * 10 + i));
        }
    }
    for (uint64_t m = 0; m < 300; m++) {
        add_minute_frame(T0 - 48 * HOUR + m * MIN + 10 * S, 7);
    }

    assert(near(T0 + 34 * S) == CAMBOT_FOOTAGE_FOUND);
    assert(frame.t_ms == T0 + 34 * S && frame.offset == 340 && frame.length == 100);
    assert(strstr(frame.mjpg, "/2026-12-14/15/2026-12-14T15-53-00Z.mjpg"));
    assert(report.opened == 1 && report.errors == 0);

    /* After the last frame (T0 + 119 s): within 60 s, then too far. */
    assert(near(T0 + 179 * S) == CAMBOT_FOOTAGE_FOUND && frame.t_ms == T0 + 119 * S);
    assert(near(T0 + 180 * S) == CAMBOT_FOOTAGE_NONE);
    assert(near(T0 - 60 * S) == CAMBOT_FOOTAGE_FOUND && frame.t_ms == T0);
    assert(near(T0 - 61 * S) == CAMBOT_FOOTAGE_NONE && report.errors == 0);
    /* The reported bug: a time with nothing near it got a picture from days away. */
    assert(near(T0 - 24 * HOUR) == CAMBOT_FOOTAGE_NONE);
    assert(report.opened <= 4);

    /* One frame in a minute is found from anywhere in that minute. */
    uint64_t lone = T0 + 10 * MIN;
    add_minute_frame(lone, 1);
    assert(near(lone + 59 * S) == CAMBOT_FOOTAGE_FOUND && frame.t_ms == lone);
    /* The nearer of two, across minute files. */
    add_minute_frame(lone + 70 * S, 2);
    assert(near(lone + 50 * S) == CAMBOT_FOOTAGE_FOUND && frame.t_ms == lone + 70 * S);
    assert(near(lone + 30 * S) == CAMBOT_FOOTAGE_FOUND && frame.t_ms == lone);

    /* Frames without a clock time are skipped; so is a torn last record. */
    char path[800];
    uint64_t odd = T0 + 20 * MIN;
    path_of(path, sizeof path, odd, MINUTE_IDX);
    add(path, 0, 0, 100);
    add(path, cambot_idx_undated(5000), 0, 100);
    FILE *torn = fopen(path, "ab");
    fwrite("xxxxx", 1, 5, torn);
    fclose(torn);
    assert(near(odd + 5 * S) == CAMBOT_FOOTAGE_NONE && report.errors == 0);

    /* A re-dated file holds three hours, named after its first frame. */
    uint64_t start = T0 - 10 * HOUR + 7 * S;
    path_of(path, sizeof path, start, REDATED_IDX);
    for (uint32_t s = 0; s < 3 * 3600; s += 2) {
        add(path, start + s * S, s, 50);
    }
    uint64_t in = start + 9000 * S;
    assert(near(in) == CAMBOT_FOOTAGE_FOUND && frame.t_ms == in && frame.offset == 9000);
    assert(strstr(frame.mjpg, "07Z-redated.mjpg"));
    assert(near(start - 30 * S) == CAMBOT_FOOTAGE_FOUND && frame.t_ms == start);
    assert(near(start + 10798 * S + 40 * S) == CAMBOT_FOOTAGE_FOUND && frame.t_ms == start + 10798 * S);
    assert(near(start + 10798 * S + 61 * S) == CAMBOT_FOOTAGE_NONE);

    /* Ranges: both ends included, in time order, over files of both kinds. */
    assert(each(T0 + 50 * S, T0 + 69 * S) == 60 && sorted && report.errors == 0);
    add_minute_frame(start + 10800 * S + MIN, 3);
    assert(each(start + 10790 * S, start + 10800 * S + 2 * MIN) == 6 && sorted);
    assert(each(T0 + 30 * MIN, T0 + 40 * MIN) == 0 && report.errors == 0);
    assert(each(T0 + 5 * S, T0) == 0);
    stop_after = 5;
    assert(each(T0, T0 + MIN) == 5);
    stop_after = 0;

    /* A card error is not "no picture". A folder in the place of an index
     * file opens but cannot be read, for root as well. */
    uint64_t bad = T0 + 5 * HOUR;
    path_of(path, sizeof path, bad, MINUTE_IDX);
    assert(mkdir(path, 0775) == 0);
    assert(near(bad + 5 * S) == CAMBOT_FOOTAGE_FAILED);
    assert(report.errors >= 1 && report.err != 0 && strcmp(report.path, path) == 0);
    assert(each(bad, bad + 5 * S) == 0 && report.errors >= 1);
    /* A frame elsewhere does not hide it, unless it is as good as any. */
    add_minute_frame(bad - 1 * S, 9);
    assert(near(bad + 20 * S) == CAMBOT_FOOTAGE_FAILED);
    assert(near(bad) == CAMBOT_FOOTAGE_FOUND && frame.t_ms == bad - 1 * S);

    /* Every open failing (no file slots, as when the SD driver had no
     * memory) is a failure too, not a missing file. */
    FILE *held[4096];
    int n = 0;
    while (n < 4096 && (held[n] = fopen("/dev/null", "rb")) != NULL) {
        n++;
    }
    if (n < 4096) {
        assert(near(T0 + 34 * S) == CAMBOT_FOOTAGE_FAILED && report.err == EMFILE);
    }
    while (n > 0) {
        fclose(held[--n]);
    }
    assert(near(T0 + 34 * S) == CAMBOT_FOOTAGE_FOUND);

    /* Minutes on the card, whatever the camera remembers since it started. */
    uint64_t minutes[400];
    uint64_t old = T0 - 48 * HOUR;
    assert(cambot_footage_minutes(rec, old, old + 9 * MIN, minutes, 400, &report) == 10);
    assert(minutes[0] == old && minutes[9] == old + 9 * MIN && report.opened == 0);
    assert(cambot_footage_minutes(rec, old + 30 * S, old + 90 * S, minutes, 400, &report) == 2);
    assert(minutes[0] == old);
    assert(cambot_footage_minutes(rec, old, old + 10 * HOUR, minutes, 400, &report) == 300);
    assert(cambot_footage_minutes(rec, old, old + 10 * HOUR, minutes, 7, &report) == 7);
    assert(cambot_footage_minutes(rec, T0 - 20 * HOUR, T0 - 19 * HOUR, minutes, 400, &report) == 0);
    assert(report.errors == 0);
    assert(cambot_footage_oldest(rec, &report) == old && report.errors == 0);
    /* A re-dated file counts for every minute it spans. */
    uint64_t lost = T0 - 60 * HOUR + 20 * S;
    path_of(path, sizeof path, lost, REDATED_IDX);
    for (uint64_t s = 0; s < 150; s++) {
        add(path, lost + s * S, 0, 100);
    }
    assert(cambot_footage_minutes(rec, lost - 5 * MIN, lost + 5 * MIN, minutes, 400, &report) == 3);
    assert(minutes[0] == T0 - 60 * HOUR && minutes[2] == T0 - 60 * HOUR + 2 * MIN);
    assert(cambot_footage_oldest(rec, &report) == lost);
    assert(cambot_footage_oldest("no-such-folder", &report) == 0 && report.errors == 0);
    test_motion();
    puts("footage ok");
    return 0;
}
