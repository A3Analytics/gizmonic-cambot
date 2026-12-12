#pragma once

/* Shared masked live frame (requirement P-5). ESP-IDF-free, so the host tests
 * in test/host/c/test_live_frame.c cover it.
 *
 * One masked copy of the recorder's newest frame, keyed by the recorder's
 * frame sequence, shared by every live-view request:
 *
 *   - a request for the frame already cached is served from the cache (HIT);
 *   - a request that arrives while a face search is running joins it (JOIN)
 *     and gets the same bytes and privacy value when it finishes;
 *   - otherwise the request starts the one search for its frame (FILL).
 *
 * So N viewers cost one face search per recorder frame they see, not N.
 *
 * With reuse_ms set, a cached frame younger than reuse_ms is also a HIT for a
 * request that saw a newer recorder frame. This caps the cost at one search
 * per reuse_ms however many viewers poll, at the price of a frame up to
 * reuse_ms older. The cached bytes are still masked. The caller reports the
 * time with cambot_live_set_time() before cambot_live_begin() and
 * cambot_live_finish(). reuse_ms 0 (the default) turns this off.
 * The caller supplies the lock: every function here must be called with the
 * caller's mutex held, except cambot_live_init().
 *
 * Fail closed: a failed or timed-out search clears the cache, so the joiners
 * of that search and later requests get nothing until a search succeeds.
 * Only masked results (cacheable) are ever stored: a frame sent unchanged
 * because masking was off is never served from the cache. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    CAMBOT_LIVE_BYPASS = 0, /* masking is off: filter directly, do not cache */
    CAMBOT_LIVE_HIT,        /* cache holds this frame: copy it out and send */
    CAMBOT_LIVE_JOIN,       /* a search is running: wait for it, then copy out */
    CAMBOT_LIVE_FILL,       /* run the search, then cambot_live_finish() */
} cambot_live_action_t;

#define CAMBOT_LIVE_PRIVACY_MAX 12

typedef struct {
    /* Allocator for the cached bytes (PSRAM on the camera). */
    void *(*alloc)(size_t size);
    void (*release)(void *ptr);

    bool have;     /* jpeg holds a masked frame */
    uint32_t seq;  /* recorder frame sequence of the cached bytes */
    uint8_t *jpeg;
    size_t len, cap;
    char privacy[CAMBOT_LIVE_PRIVACY_MAX]; /* X-Cambot-Privacy of the cached bytes */

    uint32_t reuse_ms;  /* serve a cached frame this young even if a newer one exists; 0 = off */
    uint32_t now_ms;    /* caller's clock, from cambot_live_set_time() */
    uint32_t stored_ms; /* now_ms when the cached bytes were stored */

    bool filling;        /* a search is running */
    uint32_t fill_seq;   /* the frame it is masking */
    uint32_t generation; /* counts finished searches */

    /* Counters for the log and the privacy status. */
    uint32_t searches, hits, joins, failures, bypassed;
} cambot_live_cache_t;

/* alloc/release may be NULL for malloc/free. */
void cambot_live_init(cambot_live_cache_t *cache, void *(*alloc)(size_t), void (*release)(void *));

/* Report the current time in milliseconds (any monotonic clock; wraps). */
void cambot_live_set_time(cambot_live_cache_t *cache, uint32_t now_ms);

/* Decide what a request for recorder frame `seq` does. On JOIN, *generation
 * receives the value to pass to cambot_live_joined(). */
cambot_live_action_t cambot_live_begin(cambot_live_cache_t *cache, uint32_t seq, bool masking_on,
                                       uint32_t *generation);

/* The FILL request's search finished. ok: the search produced bytes that may
 * be sent. cacheable: they are masked (outcome clear, masked or whole), not
 * passed through because masking was turned off meanwhile. Returns false if
 * the bytes could not be stored; the cache is then empty, and the FILL
 * request may still send its own bytes. */
bool cambot_live_finish(cambot_live_cache_t *cache, uint32_t seq, bool ok, bool cacheable, const uint8_t *jpeg,
                        size_t len, const char *privacy);

/* For a JOIN: true once the joined search has finished. */
bool cambot_live_joined(const cambot_live_cache_t *cache, uint32_t generation);

/* Copy the cached frame out. Returns false when the cache is empty (the last
 * search failed) or dst is too small; the caller then sends nothing. */
bool cambot_live_copy(const cambot_live_cache_t *cache, uint8_t *dst, size_t cap, size_t *len, uint32_t *seq,
                      char privacy[CAMBOT_LIVE_PRIVACY_MAX]);

/* Forget the cached frame (masking was turned off or on). */
void cambot_live_clear(cambot_live_cache_t *cache);
