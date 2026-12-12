#include "cambot_live_frame.h"

#include <stdlib.h>
#include <string.h>

void cambot_live_init(cambot_live_cache_t *cache, void *(*alloc)(size_t), void (*release)(void *)) {
    memset(cache, 0, sizeof *cache);
    cache->alloc = alloc ? alloc : malloc;
    cache->release = release ? release : free;
}

cambot_live_action_t cambot_live_begin(cambot_live_cache_t *cache, uint32_t seq, bool masking_on,
                                       uint32_t *generation) {
    if (!masking_on) {
        cache->bypassed++;
        return CAMBOT_LIVE_BYPASS;
    }
    /* The cache may already hold a newer frame than the one this request saw,
     * if a search finished between the request's peek and this call. */
    bool fresh = cache->reuse_ms && (uint32_t)(cache->now_ms - cache->stored_ms) < cache->reuse_ms;
    if (cache->have && ((int32_t)(cache->seq - seq) >= 0 || fresh)) {
        cache->hits++;
        return CAMBOT_LIVE_HIT;
    }
    if (cache->filling) {
        cache->joins++;
        if (generation) {
            *generation = cache->generation;
        }
        return CAMBOT_LIVE_JOIN;
    }
    cache->filling = true;
    cache->fill_seq = seq;
    cache->searches++;
    return CAMBOT_LIVE_FILL;
}

bool cambot_live_finish(cambot_live_cache_t *cache, uint32_t seq, bool ok, bool cacheable, const uint8_t *jpeg,
                        size_t len, const char *privacy) {
    cache->filling = false;
    cache->generation++;
    cache->have = false;
    if (!ok) {
        cache->failures++;
        return false;
    }
    if (!cacheable || !jpeg || len == 0 || !privacy || strlen(privacy) >= CAMBOT_LIVE_PRIVACY_MAX) {
        return false;
    }
    if (len > cache->cap) {
        uint8_t *bigger = cache->alloc(len);
        if (!bigger) {
            return false;
        }
        if (cache->jpeg) {
            cache->release(cache->jpeg);
        }
        cache->jpeg = bigger;
        cache->cap = len;
    }
    memcpy(cache->jpeg, jpeg, len);
    cache->len = len;
    cache->seq = seq;
    cache->stored_ms = cache->now_ms;
    strcpy(cache->privacy, privacy);
    cache->have = true;
    return true;
}

void cambot_live_set_time(cambot_live_cache_t *cache, uint32_t now_ms) {
    cache->now_ms = now_ms;
}

bool cambot_live_joined(const cambot_live_cache_t *cache, uint32_t generation) {
    return cache->generation != generation;
}

bool cambot_live_copy(const cambot_live_cache_t *cache, uint8_t *dst, size_t cap, size_t *len, uint32_t *seq,
                      char privacy[CAMBOT_LIVE_PRIVACY_MAX]) {
    if (!cache->have || !dst || cache->len > cap) {
        return false;
    }
    memcpy(dst, cache->jpeg, cache->len);
    if (len) {
        *len = cache->len;
    }
    if (seq) {
        *seq = cache->seq;
    }
    if (privacy) {
        memcpy(privacy, cache->privacy, CAMBOT_LIVE_PRIVACY_MAX);
    }
    return true;
}

void cambot_live_clear(cambot_live_cache_t *cache) {
    cache->have = false;
}
