#include "cambot_alert.h"

#include <stdio.h>
#include <string.h>

int cambot_alert_edge(int *previous_hit, double score, int when_yes) {
    int yes;
    int hit;
    int send;
    if (!previous_hit) {
        return 0;
    }
    yes = score >= 0.5;
    hit = when_yes ? yes : !yes;
    send = hit && !*previous_hit;
    *previous_hit = hit;
    return send;
}

void cambot_alert_event(cambot_alert_event_t *event, int64_t at, const char *noul, bool when_yes, double score,
                        bool ok, int http_status, int latency_ms) {
    if (!event) {
        return;
    }
    memset(event, 0, sizeof *event);
    event->at = at;
    snprintf(event->noul, sizeof event->noul, "%s", noul ? noul : "");
    snprintf(event->when, sizeof event->when, "%s", when_yes ? "yes" : "no");
    event->score = score;
    event->http_status = http_status > 0 && http_status < 1000 ? http_status : 0;
    event->latency_ms = latency_ms >= 0 ? latency_ms : -1;
    snprintf(event->error, sizeof event->error, "%s", ok ? "" : event->http_status ? "http" : "network");
}

void cambot_alert_log_note(cambot_alert_log_t *log, const cambot_alert_event_t *event) {
    if (!log || !event) {
        return;
    }
    if (event->error[0]) {
        log->failed++;
        log->last_failure = *event;
    } else {
        log->sent++;
        log->last_sent = *event;
    }
}
