/* Times in API and MCP requests: every form the tool descriptions offer. */
#define _POSIX_C_SOURCE 200809L

#include "cambot_clock.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#define NOW 1797263614 /* 2026-12-14T15:53:34Z */

static time_t parse(const char *text) {
    time_t out = -1;
    return cambot_parse_bound(text, NOW, &out) ? out : -1;
}

int main(void) {
    setenv("TZ", "PST8PDT,M3.2.0,M11.1.0", 1);
    tzset();
    assert(parse("now") == NOW);
    assert(parse(" now") == NOW);
    assert(parse("-0s") == NOW);
    assert(parse("-30s") == NOW - 30);
    assert(parse("-5m") == NOW - 300);
    assert(parse("-12h") == NOW - 12 * 3600);
    assert(parse("-2d") == NOW - 2 * 86400);
    assert(parse("2026-12-14T15:53:34Z") == NOW);
    assert(parse("2026-12-14T15:53:34.000Z") == NOW);
    assert(parse("2026-12-14T07:53:34-08:00") == NOW);
    assert(parse("07:53:34") == NOW);
    assert(parse("07:53") == NOW - 34);
    assert(parse("") == -1);
    assert(parse("nowish") == -1);
    assert(parse("NaN") == -1);
    assert(parse("-5") == -1);
    assert(parse("-5w") == -1);
    assert(parse(NULL) == -1);

    time_t at[6];
    assert(cambot_spread_times(NOW, NOW + 90, 4, at) == 4);
    assert(at[0] == NOW && at[1] == NOW + 30 && at[2] == NOW + 60 && at[3] == NOW + 90);
    assert(cambot_spread_times(NOW, NOW + 90, 1, at) == 1 && at[0] == NOW);
    /* Shorter than the count: no second twice. */
    assert(cambot_spread_times(NOW, NOW + 2, 6, at) == 3 && at[2] == NOW + 2);
    assert(cambot_spread_times(NOW, NOW, 4, at) == 1 && at[0] == NOW);
    puts("clock ok");
    return 0;
}
