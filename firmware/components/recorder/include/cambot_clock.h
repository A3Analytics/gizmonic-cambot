#pragma once

#include <stdbool.h>
#include <time.h>

/* A time in an API or MCP request: ISO 8601 (2026-12-14T15:53:34Z or with an
 * offset), "now", relative to now (-30s, -5m, -12h, -2d), or a clock time
 * today in the camera's zone (19:30 or 19:30:05). False for anything else. */
bool cambot_parse_bound(const char *text, time_t now, time_t *out);

/* count times spread evenly from start to end, both included; just start for a
 * count of 1. Times that would repeat are left out, so a short range gives
 * fewer. Returns how many were written. */
int cambot_spread_times(time_t start, time_t end, int count, time_t *out);
