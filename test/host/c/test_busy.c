#include <stdio.h>
#include <string.h>

#include "cambot_busy.h"

static int failures;
#define CHECK(x)                                                    \
    do {                                                            \
        if (!(x)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); \
            failures++;                                             \
        }                                                           \
    } while (0)

static void idle_does_not_preempt(void) {
    cambot_busy_t b;
    cambot_busy_init(&b);
    char label[CAMBOT_BUSY_LABEL_MAX] = "x";
    uint32_t waiting = 99;
    CHECK(!cambot_busy_preempt(&b, label, &waiting));
    CHECK(waiting == 99);
    CHECK(b.preempted == 0);
}

static void reports_the_oldest_request(void) {
    cambot_busy_t b;
    cambot_busy_init(&b);
    int clip = cambot_busy_enter(&b, "clip");
    int frame = cambot_busy_enter(&b, "frame");
    CHECK(clip >= 0 && frame >= 0 && clip != frame);
    char label[CAMBOT_BUSY_LABEL_MAX];
    uint32_t waiting = 0;
    CHECK(cambot_busy_preempt(&b, label, &waiting));
    CHECK(strcmp(label, "clip") == 0);
    CHECK(waiting == 2);
    cambot_busy_leave(&b, clip);
    CHECK(cambot_busy_preempt(&b, label, &waiting));
    CHECK(strcmp(label, "frame") == 0);
    CHECK(waiting == 1);
    cambot_busy_leave(&b, frame);
    CHECK(!cambot_busy_preempt(&b, label, &waiting));
    CHECK(b.preempted == 2);
    CHECK(b.handled == 2);
    CHECK(b.active == 0);
}

static void reused_slot_keeps_order(void) {
    /* Slot 0 frees and is taken again by a newer request: the older one in
     * slot 1 is still the one reported. */
    cambot_busy_t b;
    cambot_busy_init(&b);
    int a = cambot_busy_enter(&b, "frame");
    int mcp = cambot_busy_enter(&b, "mcp");
    cambot_busy_leave(&b, a);
    int clip = cambot_busy_enter(&b, "clip");
    CHECK(clip == a);
    char label[CAMBOT_BUSY_LABEL_MAX];
    CHECK(cambot_busy_preempt(&b, label, NULL));
    CHECK(strcmp(label, "mcp") == 0);
    cambot_busy_leave(&b, mcp);
    cambot_busy_leave(&b, clip);
}

static void order_wraps(void) {
    cambot_busy_t b;
    cambot_busy_init(&b);
    b.next_order = 0xfffffffeu;
    int first = cambot_busy_enter(&b, "noul_test");
    cambot_busy_enter(&b, "frame");
    cambot_busy_enter(&b, "clip"); /* order wrapped to 0 */
    char label[CAMBOT_BUSY_LABEL_MAX];
    CHECK(cambot_busy_preempt(&b, label, NULL));
    CHECK(strcmp(label, "noul_test") == 0);
    cambot_busy_leave(&b, first);
    CHECK(cambot_busy_preempt(&b, label, NULL));
    CHECK(strcmp(label, "frame") == 0);
}

static void overflow_still_counts(void) {
    cambot_busy_t b;
    cambot_busy_init(&b);
    int tokens[CAMBOT_BUSY_SLOTS];
    for (int i = 0; i < CAMBOT_BUSY_SLOTS; i++) {
        tokens[i] = cambot_busy_enter(&b, "frame");
        CHECK(tokens[i] == i);
    }
    int extra = cambot_busy_enter(&b, "clip");
    CHECK(extra == -1);
    CHECK(b.active == CAMBOT_BUSY_SLOTS + 1);
    for (int i = 0; i < CAMBOT_BUSY_SLOTS; i++) {
        cambot_busy_leave(&b, tokens[i]);
    }
    /* Only the slotless one is left: still busy, with a generic label. */
    char label[CAMBOT_BUSY_LABEL_MAX];
    uint32_t waiting = 0;
    CHECK(cambot_busy_preempt(&b, label, &waiting));
    CHECK(strcmp(label, "request") == 0);
    CHECK(waiting == 1);
    cambot_busy_leave(&b, extra);
    CHECK(!cambot_busy_preempt(&b, label, &waiting));
    /* Leaving twice, or with nothing in, changes nothing. */
    cambot_busy_leave(&b, -1);
    cambot_busy_leave(&b, tokens[0]);
    cambot_busy_leave(&b, 99);
    CHECK(b.active == 0);
    CHECK(b.overflow == 0);
    CHECK(b.handled == CAMBOT_BUSY_SLOTS + 1);
}

static void labels_are_json_safe(void) {
    cambot_busy_t b;
    cambot_busy_init(&b);
    cambot_busy_enter(&b, "a\"b\\c<d>_e_very_long_label_indeed");
    char label[CAMBOT_BUSY_LABEL_MAX];
    CHECK(cambot_busy_preempt(&b, label, NULL));
    CHECK(strcmp(label, "abcd_e_very_lon") == 0);
    cambot_busy_init(&b);
    cambot_busy_enter(&b, "\"\"");
    CHECK(cambot_busy_preempt(&b, label, NULL));
    CHECK(strcmp(label, "request") == 0);
}

static void paused_body(void) {
    char out[192];
    int n = cambot_busy_paused_json("clip", 2, out, sizeof out);
    CHECK(n > 0 && (size_t)n == strlen(out));
    CHECK(strcmp(out,
                 "{\"error\":\"Live view paused while the camera answers another request.\","
                 "\"live\":\"paused\",\"reason\":\"request\",\"request\":\"clip\",\"waiting\":2}") == 0);
    CHECK(cambot_busy_paused_json("x\"y", 1, out, sizeof out) > 0);
    CHECK(strstr(out, "\"request\":\"xy\"") != NULL);
    char tiny[16];
    CHECK(cambot_busy_paused_json("clip", 1, tiny, sizeof tiny) == -1);
}

int main(void) {
    idle_does_not_preempt();
    reports_the_oldest_request();
    reused_slot_keeps_order();
    order_wraps();
    overflow_still_counts();
    labels_are_json_safe();
    paused_body();
    if (failures) {
        fprintf(stderr, "%d failures\n", failures);
        return 1;
    }
    puts("busy ok");
    return 0;
}
