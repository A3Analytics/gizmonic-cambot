#include "cambot_busy.h"

#include <stdio.h>
#include <string.h>

void cambot_busy_init(cambot_busy_t *busy) {
    memset(busy, 0, sizeof *busy);
}

/* Keep only [a-z_], so the label can go into JSON unescaped. */
static void copy_label(char dst[CAMBOT_BUSY_LABEL_MAX], const char *src) {
    size_t n = 0;
    for (; src && *src && n < CAMBOT_BUSY_LABEL_MAX - 1; src++) {
        char c = *src;
        if ((c >= 'a' && c <= 'z') || c == '_') {
            dst[n++] = c;
        }
    }
    dst[n] = '\0';
    if (n == 0) {
        snprintf(dst, CAMBOT_BUSY_LABEL_MAX, "request");
    }
}

int cambot_busy_enter(cambot_busy_t *busy, const char *label) {
    busy->active++;
    for (int i = 0; i < CAMBOT_BUSY_SLOTS; i++) {
        if (!busy->slot[i].used) {
            busy->slot[i].used = true;
            busy->slot[i].order = busy->next_order++;
            copy_label(busy->slot[i].label, label);
            return i;
        }
    }
    busy->overflow++;
    return -1;
}

void cambot_busy_leave(cambot_busy_t *busy, int token) {
    if (token >= 0 && token < CAMBOT_BUSY_SLOTS) {
        if (!busy->slot[token].used) {
            return; /* already left */
        }
        busy->slot[token].used = false;
    } else if (busy->overflow > 0) {
        busy->overflow--;
    } else {
        return;
    }
    if (busy->active > 0) {
        busy->active--;
    }
    busy->handled++;
}

bool cambot_busy_preempt(cambot_busy_t *busy, char label[CAMBOT_BUSY_LABEL_MAX], uint32_t *waiting) {
    if (busy->active == 0) {
        return false;
    }
    int oldest = -1;
    for (int i = 0; i < CAMBOT_BUSY_SLOTS; i++) {
        /* Compare ages, not raw values, so the order counter may wrap. */
        if (busy->slot[i].used &&
            (oldest < 0 || (int32_t)(busy->slot[i].order - busy->slot[oldest].order) < 0)) {
            oldest = i;
        }
    }
    snprintf(label, CAMBOT_BUSY_LABEL_MAX, "%s", oldest >= 0 ? busy->slot[oldest].label : "request");
    if (waiting) {
        *waiting = busy->active;
    }
    busy->preempted++;
    return true;
}

int cambot_busy_paused_json(const char *label, uint32_t waiting, char *dst, size_t cap) {
    char safe[CAMBOT_BUSY_LABEL_MAX];
    copy_label(safe, label);
    int w = snprintf(dst, cap,
                     "{\"error\":\"Live view paused while the camera answers another request.\","
                     "\"live\":\"paused\",\"reason\":\"request\",\"request\":\"%s\",\"waiting\":%u}",
                     safe, (unsigned)waiting);
    return w < 0 || (size_t)w >= cap ? -1 : w;
}
