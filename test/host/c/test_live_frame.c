#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cambot_live_frame.h"

static int failures;
#define CHECK(x)                                                    \
    do {                                                            \
        if (!(x)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); \
            failures++;                                             \
        }                                                           \
    } while (0)

static int allocs;
static void *count_alloc(size_t n) {
    allocs++;
    return malloc(n);
}

static int fail_alloc_next;
static void *flaky_alloc(size_t n) {
    if (fail_alloc_next) {
        fail_alloc_next = 0;
        return NULL;
    }
    return malloc(n);
}

static const uint8_t masked_a[] = {0xff, 0xd8, 'A', 'A', 0xff, 0xd9};
static const uint8_t masked_b[] = {0xff, 0xd8, 'B', 'B', 'B', 'B', 'B', 0xff, 0xd9};

static void three_viewers_one_search(void) {
    cambot_live_cache_t c;
    cambot_live_init(&c, count_alloc, NULL);
    uint32_t gen1 = 99, gen2 = 99;
    /* Viewer 1 starts the search for frame 10; viewers 2 and 3 arrive while
     * it runs, having seen newer frames, and join it. */
    CHECK(cambot_live_begin(&c, 10, true, NULL) == CAMBOT_LIVE_FILL);
    CHECK(cambot_live_begin(&c, 11, true, &gen1) == CAMBOT_LIVE_JOIN);
    CHECK(cambot_live_begin(&c, 12, true, &gen2) == CAMBOT_LIVE_JOIN);
    CHECK(!cambot_live_joined(&c, gen1));
    CHECK(cambot_live_finish(&c, 10, true, true, masked_a, sizeof masked_a, "masked"));
    CHECK(cambot_live_joined(&c, gen1));
    CHECK(cambot_live_joined(&c, gen2));

    uint8_t out[32];
    size_t len = 0;
    uint32_t seq = 0;
    char privacy[CAMBOT_LIVE_PRIVACY_MAX];
    CHECK(cambot_live_copy(&c, out, sizeof out, &len, &seq, privacy));
    CHECK(len == sizeof masked_a && memcmp(out, masked_a, len) == 0);
    CHECK(seq == 10);
    CHECK(strcmp(privacy, "masked") == 0);

    /* Repeated requests for the same frame are hits; no new search. */
    CHECK(cambot_live_begin(&c, 10, true, NULL) == CAMBOT_LIVE_HIT);
    CHECK(cambot_live_begin(&c, 10, true, NULL) == CAMBOT_LIVE_HIT);
    /* A request that peeked an older frame than the cache gets the cache. */
    CHECK(cambot_live_begin(&c, 9, true, NULL) == CAMBOT_LIVE_HIT);
    /* Only a new recorder frame triggers a new search. */
    CHECK(cambot_live_begin(&c, 11, true, NULL) == CAMBOT_LIVE_FILL);
    CHECK(cambot_live_finish(&c, 11, true, true, masked_b, sizeof masked_b, "clear"));
    CHECK(cambot_live_copy(&c, out, sizeof out, &len, &seq, privacy));
    CHECK(len == sizeof masked_b && seq == 11 && strcmp(privacy, "clear") == 0);
    /* Smaller frame reuses the buffer. */
    CHECK(cambot_live_begin(&c, 12, true, NULL) == CAMBOT_LIVE_FILL);
    CHECK(cambot_live_finish(&c, 12, true, true, masked_a, sizeof masked_a, "masked"));
    CHECK(allocs == 2);

    CHECK(c.searches == 3);
    CHECK(c.joins == 2);
    CHECK(c.hits == 3);
    CHECK(c.failures == 0);
    c.release(c.jpeg);
}

static void failure_clears_and_joiners_get_nothing(void) {
    cambot_live_cache_t c;
    cambot_live_init(&c, NULL, NULL);
    uint8_t out[32];
    size_t len = 0;
    uint32_t gen = 0;
    CHECK(cambot_live_begin(&c, 1, true, NULL) == CAMBOT_LIVE_FILL);
    CHECK(cambot_live_finish(&c, 1, true, true, masked_a, sizeof masked_a, "masked"));
    CHECK(cambot_live_begin(&c, 2, true, NULL) == CAMBOT_LIVE_FILL);
    CHECK(cambot_live_begin(&c, 3, true, &gen) == CAMBOT_LIVE_JOIN);
    /* Search for frame 2 timed out: nobody may get the older bytes either. */
    CHECK(!cambot_live_finish(&c, 2, false, false, NULL, 0, NULL));
    CHECK(cambot_live_joined(&c, gen));
    CHECK(!cambot_live_copy(&c, out, sizeof out, &len, NULL, NULL));
    /* And frame 1 is no longer a hit: the next request searches again. */
    CHECK(cambot_live_begin(&c, 1, true, NULL) == CAMBOT_LIVE_FILL);
    CHECK(c.failures == 1);
    c.release(c.jpeg);
}

static void masking_off_never_cached(void) {
    cambot_live_cache_t c;
    cambot_live_init(&c, NULL, NULL);
    uint8_t out[32];
    size_t len = 0;
    /* Off: bypass, no search, no state change. */
    CHECK(cambot_live_begin(&c, 5, false, NULL) == CAMBOT_LIVE_BYPASS);
    CHECK(c.searches == 0 && !c.filling);
    /* Turned off during a search: the bytes went out unchanged and must not be
     * cached, or turning masking back on would serve them. */
    CHECK(cambot_live_begin(&c, 5, true, NULL) == CAMBOT_LIVE_FILL);
    CHECK(!cambot_live_finish(&c, 5, true, false, masked_a, sizeof masked_a, "off"));
    CHECK(!cambot_live_copy(&c, out, sizeof out, &len, NULL, NULL));
    CHECK(cambot_live_begin(&c, 5, true, NULL) == CAMBOT_LIVE_FILL);
    CHECK(cambot_live_finish(&c, 5, true, true, masked_a, sizeof masked_a, "clear"));
    /* Off with a masked frame cached: bypass, not hit. */
    CHECK(cambot_live_begin(&c, 5, false, NULL) == CAMBOT_LIVE_BYPASS);
    cambot_live_clear(&c);
    CHECK(cambot_live_begin(&c, 5, true, NULL) == CAMBOT_LIVE_FILL);
    c.release(c.jpeg);
}

static void edge_cases(void) {
    cambot_live_cache_t c;
    cambot_live_init(&c, flaky_alloc, NULL);
    uint8_t small[4];
    size_t len = 0;
    /* Allocation failure: nothing cached, next request searches. */
    fail_alloc_next = 1;
    CHECK(cambot_live_begin(&c, 1, true, NULL) == CAMBOT_LIVE_FILL);
    CHECK(!cambot_live_finish(&c, 1, true, true, masked_a, sizeof masked_a, "masked"));
    CHECK(cambot_live_begin(&c, 1, true, NULL) == CAMBOT_LIVE_FILL);
    /* Privacy value too long to store. */
    CHECK(!cambot_live_finish(&c, 1, true, true, masked_a, sizeof masked_a, "much-too-long-value"));
    CHECK(cambot_live_begin(&c, 1, true, NULL) == CAMBOT_LIVE_FILL);
    CHECK(cambot_live_finish(&c, 1, true, true, masked_a, sizeof masked_a, "whole"));
    /* Destination too small. */
    CHECK(!cambot_live_copy(&c, small, sizeof small, &len, NULL, NULL));
    /* Sequence wraps: 0xffffffff counts as older than 1, so start over. */
    CHECK(cambot_live_begin(&c, 0xffffffffu, true, NULL) == CAMBOT_LIVE_HIT);
    cambot_live_clear(&c);
    CHECK(cambot_live_begin(&c, 0xffffffffu, true, NULL) == CAMBOT_LIVE_FILL);
    CHECK(cambot_live_finish(&c, 0xffffffffu, true, true, masked_a, sizeof masked_a, "clear"));
    CHECK(cambot_live_begin(&c, 0xffffffffu, true, NULL) == CAMBOT_LIVE_HIT);
    CHECK(cambot_live_begin(&c, 0, true, NULL) == CAMBOT_LIVE_FILL);
    CHECK(cambot_live_finish(&c, 0, true, true, masked_a, sizeof masked_a, "clear"));
    CHECK(cambot_live_begin(&c, 0xffffffffu, true, NULL) == CAMBOT_LIVE_HIT);
    c.release(c.jpeg);
}

/* reuse_ms: a young cached frame serves requests for newer frames too. */
static void reuse_window(void) {
    cambot_live_cache_t c;
    cambot_live_init(&c, NULL, NULL);
    c.reuse_ms = 1000;
    static const uint8_t masked_a[] = {1, 2, 3};
    cambot_live_set_time(&c, 5000);
    CHECK(cambot_live_begin(&c, 10, true, NULL) == CAMBOT_LIVE_FILL);
    CHECK(cambot_live_finish(&c, 10, true, true, masked_a, sizeof masked_a, "masked"));
    cambot_live_set_time(&c, 5999);
    CHECK(cambot_live_begin(&c, 13, true, NULL) == CAMBOT_LIVE_HIT);
    cambot_live_set_time(&c, 6000);
    CHECK(cambot_live_begin(&c, 13, true, NULL) == CAMBOT_LIVE_FILL);
    /* A failed search empties the cache: nothing is reused. */
    CHECK(!cambot_live_finish(&c, 13, false, false, NULL, 0, NULL));
    CHECK(cambot_live_begin(&c, 13, true, NULL) == CAMBOT_LIVE_FILL);
    CHECK(cambot_live_finish(&c, 13, true, true, masked_a, sizeof masked_a, "clear"));
    /* Masking off never serves the cache, young or not. */
    CHECK(cambot_live_begin(&c, 14, false, NULL) == CAMBOT_LIVE_BYPASS);
    /* Clock wraps. */
    cambot_live_set_time(&c, 0xfffffff0u);
    CHECK(cambot_live_begin(&c, 14, true, NULL) == CAMBOT_LIVE_FILL);
    CHECK(cambot_live_finish(&c, 14, true, true, masked_a, sizeof masked_a, "clear"));
    cambot_live_set_time(&c, 100);
    CHECK(cambot_live_begin(&c, 15, true, NULL) == CAMBOT_LIVE_HIT);
    c.release(c.jpeg);
}

int main(void) {
    reuse_window();
    three_viewers_one_search();
    failure_clears_and_joiners_get_nothing();
    masking_off_never_cached();
    edge_cases();
    if (failures) {
        fprintf(stderr, "%d failures\n", failures);
        return 1;
    }
    return 0;
}
