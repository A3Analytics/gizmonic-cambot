#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* previous_hit is 0 or 1 and is updated to the current hit.
 * when_yes selects the alert side: 1 fires while score >= 0.5, 0 fires while score < 0.5.
 * Returns 1 only on the edge into that side. */

int cambot_alert_edge(int *previous_hit, double score, int when_yes);

/* What became of one alert, for the companion's alert status (GET
 * /api/v1/health, "alerts"). Plain C so it runs in host tests. Never holds the
 * alert web address: only the noul, the side, the time and the reply. */
typedef struct {
    int64_t at;        /* Unix seconds when the POST finished; 0 for none */
    char noul[48];     /* the noul's name */
    char when[4];      /* "yes" or "no": the side that fired */
    double score;      /* the score that fired it */
    int http_status;   /* the web address's reply; 0 when there was none */
    int latency_ms;    /* from the keyframe's capture to the reply; -1 unknown */
    char error[12];    /* "" when sent, else "http" (a reply outside 2xx) or "network" */
} cambot_alert_event_t;

typedef struct {
    uint32_t sent;
    uint32_t failed;
    cambot_alert_event_t last_sent;
    cambot_alert_event_t last_failure;
} cambot_alert_log_t;

/* Fill one event. noul is copied and cut to fit. error is set from ok and
 * http_status. */
void cambot_alert_event(cambot_alert_event_t *event, int64_t at, const char *noul, bool when_yes, double score,
                        bool ok, int http_status, int latency_ms);

/* Count the event and keep it as the last sent or the last failure. */
void cambot_alert_log_note(cambot_alert_log_t *log, const cambot_alert_event_t *event);
