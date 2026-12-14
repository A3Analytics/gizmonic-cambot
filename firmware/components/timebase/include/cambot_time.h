#pragma once

/* The camera clock (requirement P-4). Sources and the rules for which one
 * wins are in cambot_timesync.h. */

#include <stdbool.h>
#include <stdint.h>

#include "cambot_timesync.h"

/* Apply the time zone and start NTP and the HTTP fallback. Call once, after
 * esp_netif_init() and the default event loop, before Wi-Fi starts, so the
 * DHCP request asks for an NTP server (option 42). */
void cambot_time_start(const char *iana);

/* True once any source set the clock since boot. */
bool cambot_time_synced(void);

cambot_time_source_t cambot_time_source(void);

/* Use an IANA zone for local time (the daily budget, the HTML page). Returns
 * false, and uses UTC, for a zone not in cambot_tz.h's table. */
bool cambot_time_set_zone(const char *iana);

/* POST /api/v1/time: the companion's clock, Unix ms. *offset_ms is the
 * camera's clock minus that value before any change. Values outside
 * cambot_time_plausible() must be refused by the caller. */
cambot_time_verdict_t cambot_time_set_from_companion(int64_t epoch_ms, int64_t *offset_ms);

/* Unix ms minus esp_timer ms right now: add it to a time since boot to date
 * it. Meaningful only once the clock is set. */
int64_t cambot_time_boot_offset_ms(void);
