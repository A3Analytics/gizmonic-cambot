#pragma once

/* Finding recorded frames on the card by time.
 *
 * The folder layout gives the file names (firmware-repo-plan.md, storage):
 *   <rec>/YYYY-MM-DD/HH/YYYY-MM-DDTHH-MM-00Z.{mjpg,idx}       one per minute
 *   <rec>/YYYY-MM-DD/HH/YYYY-MM-DDTHH-MM-SSZ-redated.{...}    see recorder.c
 * so a lookup opens only the files that can hold the time and keeps no list
 * of paths. Listing the whole card (860 paths) used up the internal RAM the
 * SD driver needs for its DMA buffer, and every read after that failed,
 * the recorder's included.
 *
 * Plain C on stdio and dirent, so host tests run it on a real folder. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CAMBOT_FOOTAGE_PATH 160

/* The furthest a served picture may be from the time asked for. The Timeline
 * shows whole minutes as recorded, so any time in a minute with at least one
 * frame must find one: up to 59 s away. */
#define CAMBOT_FOOTAGE_NEAREST_MS 60000

/* Re-dated files are named after their first frame and can be long. Those
 * that started up to this many hours before the time asked for are found. */
#define CAMBOT_FOOTAGE_REDATED_HOURS 24

typedef struct {
    char mjpg[CAMBOT_FOOTAGE_PATH];
    uint64_t t_ms; /* Unix ms */
    uint32_t offset;
    uint32_t length;
} cambot_footage_frame_t;

/* Card errors met on the way. A file that does not exist is not an error. */
typedef struct {
    unsigned opened; /* index files opened */
    unsigned errors;
    int err; /* errno of the first error */
    char path[CAMBOT_FOOTAGE_PATH]; /* where */
} cambot_footage_report_t;

typedef enum {
    CAMBOT_FOOTAGE_FOUND,
    CAMBOT_FOOTAGE_NONE,   /* the card was read; nothing is near enough */
    CAMBOT_FOOTAGE_FAILED, /* the card could not be read; see the report */
} cambot_footage_result_t;

/* The frame nearest when_ms, at most max_ms away. After a card error, a frame
 * is returned only when it is within 2 s of when_ms; otherwise a nearer one
 * may be in the file that failed, and the answer is FAILED. */
cambot_footage_result_t cambot_footage_nearest(const char *rec, uint64_t when_ms, uint64_t max_ms,
                                               cambot_footage_frame_t *frame, cambot_footage_report_t *report);

/* Return false to stop. */
typedef bool (*cambot_footage_fn)(const cambot_footage_frame_t *frame, void *ctx);

/* Every frame from from_ms to to_ms (both included), file by file in time
 * order. Skips files it cannot read and counts them in the report. */
void cambot_footage_each(const char *rec, uint64_t from_ms, uint64_t to_ms, cambot_footage_fn fn, void *ctx,
                         cambot_footage_report_t *report);

/* The minutes with video from from_ms to to_ms, oldest first, as Unix ms.
 * Reads folder listings, not the minute files, so it also finds video from
 * before the last restart. Stops at cap; returns how many were written. */
int cambot_footage_minutes(const char *rec, uint64_t from_ms, uint64_t to_ms, uint64_t *minutes, int cap,
                           cambot_footage_report_t *report);

/* One minute of video, from its index records. */
typedef struct {
    uint64_t minute_ms;  /* start of the minute, Unix ms */
    uint32_t frames;
    uint16_t motion_max; /* the highest motion_milli of its frames, or UNKNOWN */
} cambot_footage_minute_t;

/* Not a level: scores end at 1000. */
#define CAMBOT_FOOTAGE_MOTION_UNKNOWN 0xffff

/* The most minutes one cambot_footage_motion call reads. A minute's index is
 * about 5 KB, so this is about 300 KB from 60 files. */
#define CAMBOT_FOOTAGE_MOTION_MAX 60

/* Frame count and peak motion of each minute with video from the minute of
 * from_ms to the minute of to_ms, oldest first. Reads whole index files, so a
 * range over cap minutes is cut to its first cap. One file is open at a time
 * and nothing is kept but out. between (may be NULL) runs after each file, so
 * a caller can let the recorder at the card. Returns how many were written. */
int cambot_footage_motion(const char *rec, uint64_t from_ms, uint64_t to_ms, cambot_footage_minute_t *out, int cap,
                          void (*between)(void), cambot_footage_report_t *report);

/* {"minute":"2026-12-14T15:53:00.000Z","frames":235,"motion_max":0.004}, the
 * row of GET /api/v1/recordings; without motion_max when UNKNOWN. At most CAMBOT_FOOTAGE_ROW bytes with the
 * NUL. Returns the length, or -1 if cap is too small. */
#define CAMBOT_FOOTAGE_ROW 88
int cambot_footage_minute_json(char *dst, size_t cap, const cambot_footage_minute_t *minute);

/* The start (Unix ms) of the oldest dated video on the card; 0 for none. */
uint64_t cambot_footage_oldest(const char *rec, cambot_footage_report_t *report);
