#pragma once

/* Clock decisions without ESP-IDF (requirement P-4), tested on the host by
 * test/host/c/test_timesync.c. timebase.c does the networking and calls these.
 *
 * Sources, best first:
 *   ntp        SNTP answered (pool.ntp.org, time.google.com, or the NTP
 *              server the DHCP lease offers)
 *   http       no NTP after CAMBOT_TIME_HTTP_AFTER_S: the median of the Date
 *              headers of a few plain-HTTP connectivity-check URLs
 *   companion  POST /api/v1/time from the companion app on the laptop
 *   none       not set since boot
 * NTP always wins when it answers, whatever set the clock before. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    CAMBOT_TIME_NONE = 0,
    CAMBOT_TIME_NTP,
    CAMBOT_TIME_HTTP,
    CAMBOT_TIME_COMPANION,
} cambot_time_source_t;

/* Wait this long for NTP before asking HTTP servers for the time. */
#define CAMBOT_TIME_HTTP_AFTER_S 30
/* While the clock came from HTTP, ask again this often in case drift builds up. */
#define CAMBOT_TIME_HTTP_REFRESH_S (6 * 3600)
/* POST /api/v1/time changes a clock set by HTTP or the companion only when it
 * is off by more than this, and a clock set by NTP only when it is off by more
 * than CAMBOT_TIME_NTP_OVERRIDE_MS (an NTP server that answered once and then
 * went away, or a bad one). An unset clock always takes the value. */
#define CAMBOT_TIME_RESET_MS 1000
#define CAMBOT_TIME_NTP_OVERRIDE_MS (60 * 1000)
/* No clock reading before this is believed: 2026-01-01T00:00:00Z. Anything
 * from 2100 on is refused too. */
#define CAMBOT_TIME_FLOOR_S 1767225600LL
#define CAMBOT_TIME_CEILING_S 4102444800LL

/* "ntp", "http", "companion" or "none". */
const char *cambot_time_source_name(cambot_time_source_t source);

/* True for a Unix time between the floor and the ceiling. */
bool cambot_time_plausible(int64_t epoch_s);

/* Parse an HTTP Date header in the IMF-fixdate form RFC 9110 requires
 * servers to send, "Sun, 06 Nov 1994 08:49:37 GMT". Leading and trailing
 * spaces are allowed; the weekday is checked for shape only. */
bool cambot_http_date_parse(const char *text, int64_t *epoch_s);

/* The clock offset one HTTP answer implies: Unix ms minus monotonic ms at the
 * moment the answer arrived. A Date header is truncated to the second, so the
 * server's clock was on average half a second past it; and the server stamped
 * it about half the round trip before the answer arrived. */
int64_t cambot_http_date_offset_ms(int64_t date_s, int64_t sent_mono_ms, int64_t recv_mono_ms);

/* Median of n values; sorts v in place. With an even count, the mean of the
 * two middle values (rounded toward minus infinity). n must be at least 1. */
int64_t cambot_median_i64(int64_t *v, size_t n);

/* Seconds to wait before HTTP attempt number attempt (0 is the first, after
 * the NTP grace period): 30, 60, 120, ... up to 900. */
uint32_t cambot_time_http_backoff_s(unsigned attempt);

typedef enum {
    CAMBOT_TIME_APPLY = 0,   /* set the clock */
    CAMBOT_TIME_CLOSE,       /* already within the threshold; nothing to do */
    CAMBOT_TIME_NTP_KEEPS,   /* NTP set it and the offset is under the NTP override */
} cambot_time_verdict_t;

/* Should the companion's time replace the clock? offset_ms is the camera's
 * time minus the companion's. */
cambot_time_verdict_t cambot_time_companion_verdict(cambot_time_source_t current, int64_t offset_ms);

const char *cambot_time_verdict_name(cambot_time_verdict_t verdict);

#ifdef __cplusplus
}
#endif
