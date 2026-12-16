#pragma once

/* Which slow API requests the camera is answering, so the live view can give
 * way to them. ESP-IDF-free, so test/host/c/test_busy.c covers it.
 *
 * A slow request (a recorded frame, a clip, a noul test, an MCP call) enters
 * when the HTTP task accepts it and leaves when its reply is sent. While any
 * is in, a live-frame request is preempted: it gets a short "paused" reply
 * naming the oldest request still in (the one the camera is working on)
 * instead of a face search and a JPEG.
 *
 * The caller supplies the lock: call every function with it held. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CAMBOT_BUSY_SLOTS 8
#define CAMBOT_BUSY_LABEL_MAX 16

typedef struct {
    struct {
        bool used;
        uint32_t order; /* when it entered; the smallest is the oldest */
        char label[CAMBOT_BUSY_LABEL_MAX];
    } slot[CAMBOT_BUSY_SLOTS];
    uint32_t next_order;
    uint32_t active;    /* requests in, including any without a slot */
    uint32_t overflow;  /* of those, how many found no free slot */
    uint32_t handled;   /* slow requests finished */
    uint32_t preempted; /* live-frame requests answered "paused" */
} cambot_busy_t;

void cambot_busy_init(cambot_busy_t *busy);

/* A slow request starts. label: a short name of the route, [a-z_] only
 * ("frame", "clip", "noul_test", "mcp"); longer names are cut. Returns the
 * token to pass to cambot_busy_leave(): a slot, or -1 when all slots are taken
 * (the request still counts as active). */
int cambot_busy_enter(cambot_busy_t *busy, const char *label);

/* The request from cambot_busy_enter() finished. */
void cambot_busy_leave(cambot_busy_t *busy, int token);

/* A live-frame request arrives. Returns true if it must give way; then
 * label receives the oldest active request's name ("request" if it has no
 * slot) and *waiting the number of slow requests in. Counts the preemption. */
bool cambot_busy_preempt(cambot_busy_t *busy, char label[CAMBOT_BUSY_LABEL_MAX], uint32_t *waiting);

/* The body of the "paused" reply:
 *   {"error":"...","live":"paused","reason":"request","request":"<label>","waiting":<n>}
 * Returns the length written, or -1 if cap is too small. */
int cambot_busy_paused_json(const char *label, uint32_t waiting, char *dst, size_t cap);
