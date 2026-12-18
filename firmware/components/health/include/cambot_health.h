#pragma once

/* Camera health (requirements T-3, A-11, P-4): one snapshot, rendered three
 * ways. GET /health (no password) and GET / (the same facts as a small HTML
 * page) show only the coarse facts; GET /api/v1/health (Bearer token) adds the
 * detail the companion's Health page needs.
 *
 * Nothing here calls ESP-IDF: the firmware fills a cambot_health_t and these
 * functions decide the status and render it, so they run in host tests. No
 * field may hold a picture, caption, index text, key, token or network detail
 * other than the RSSI. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CAMBOT_HEALTH_WEAK_RSSI (-80) /* dBm; below this the link is weak */
#define CAMBOT_HEALTH_PROBLEM_MAX 8

/* One alert, as GET /api/v1/health reports it. Never the web address. */
typedef struct {
    int64_t at;      /* Unix seconds; 0 for none */
    char noul[48];   /* the noul's name */
    char when[4];    /* "yes" or "no" */
    int http_status; /* the reply's status; 0 for none */
    int latency_ms;  /* keyframe taken to reply; -1 unknown */
    char error[12];  /* "", "http" or "network" */
} cambot_health_alert_t;

typedef struct {
    /* Public: /health and / */
    char id[24];   /* cambot-XXXX */
    char name[32]; /* today the mDNS instance name, which is the id */
    char fw[32];   /* app version */
    uint32_t uptime_s;
    bool have_rssi; /* false when Wi-Fi is not connected */
    int rssi;       /* dBm */
    bool time_synced;
    char time_source[12]; /* ntp, http, companion or none */
    bool sd_present;    /* card mounted */
    bool sd_ok;         /* mounted and its size could be read */
    uint32_t sd_free_mb;
    uint32_t sd_total_mb;
    bool camera_ok; /* sensor started */
    bool recording;
    double fps;     /* frames written in the last complete minute / 60 */
    bool face_mask; /* faces masked in frames that leave the camera */
    bool configured; /* a camera password (API token) is saved */

    /* Detail: /api/v1/health only */
    bool indexing;          /* captions with the model */
    bool watch;             /* JEV watch questions */
    int hours_kept;         /* hour folders of video on the card; -1 unknown */
    int model_frames_today; /* frames indexed today */
    int model_frames_cap;   /* daily cap on indexed frames */
    char last_model_error[48]; /* short code, empty for none */
    int64_t last_model_error_at; /* Unix seconds, 0 for none */
    uint32_t heap_free;
    uint32_t heap_min_free;
    uint32_t psram_free;
    bool keep_on;              /* indexing switches restored at boot */
    uint32_t alerts_sent;      /* since boot */
    uint32_t alerts_failed;
    cambot_health_alert_t last_alert;         /* at 0 for none */
    cambot_health_alert_t last_alert_failure; /* at 0 for none */
} cambot_health_t;

/* "setup" when no password is saved, else "degraded" when any problem is
 * found, else "ok". */
const char *cambot_health_status(const cambot_health_t *h);

/* The problem codes for h, in a fixed order, at most CAMBOT_HEALTH_PROBLEM_MAX.
 * Returns the count. */
int cambot_health_problems(const cambot_health_t *h, const char **out, int cap);

/* JSON for /health (detail false) or /api/v1/health (detail true). Returns the
 * length written, or -1 if it did not fit (dst then holds "{}" when cap > 2). */
int cambot_health_json(const cambot_health_t *h, bool detail, char *dst, size_t cap);

/* The HTML page for GET /. Same return rule as cambot_health_json; on overflow
 * dst holds an empty string. */
int cambot_health_html(const cambot_health_t *h, char *dst, size_t cap);

#ifdef __cplusplus
}
#endif
