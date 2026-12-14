/* Clock decisions without ESP-IDF. See cambot_timesync.h. */

#include "cambot_timesync.h"

#include <stdlib.h>
#include <string.h>

const char *cambot_time_source_name(cambot_time_source_t source) {
    switch (source) {
    case CAMBOT_TIME_NTP:
        return "ntp";
    case CAMBOT_TIME_HTTP:
        return "http";
    case CAMBOT_TIME_COMPANION:
        return "companion";
    case CAMBOT_TIME_NONE:
        break;
    }
    return "none";
}

bool cambot_time_plausible(int64_t epoch_s) {
    return epoch_s >= CAMBOT_TIME_FLOOR_S && epoch_s < CAMBOT_TIME_CEILING_S;
}

/* Days since 1970-01-01 for a proleptic Gregorian date (H. Hinnant). */
static int64_t days_from_civil(int64_t y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

static bool is_leap(int64_t y) {
    return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

/* Exactly n ASCII digits at *p; advances p. */
static bool digits(const char **p, int n, int *out) {
    int v = 0;
    for (int i = 0; i < n; i++) {
        char c = (*p)[i];
        if (c < '0' || c > '9') {
            return false;
        }
        v = v * 10 + (c - '0');
    }
    *p += n;
    *out = v;
    return true;
}

static bool expect(const char **p, char c) {
    if (**p != c) {
        return false;
    }
    (*p)++;
    return true;
}

static bool is_alpha(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

bool cambot_http_date_parse(const char *text, int64_t *epoch_s) {
    static const char MONTHS[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    static const unsigned char MDAYS[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (!text || !epoch_s) {
        return false;
    }
    const char *p = text;
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    /* "Sun, " */
    if (!is_alpha(p[0]) || !is_alpha(p[1]) || !is_alpha(p[2])) {
        return false;
    }
    p += 3;
    if (!expect(&p, ',') || !expect(&p, ' ')) {
        return false;
    }
    int day, year, hour, minute, second;
    if (!digits(&p, 2, &day) || !expect(&p, ' ')) {
        return false;
    }
    int month = 0;
    for (int i = 0; i < 12; i++) {
        if (strncmp(p, MONTHS + i * 3, 3) == 0) {
            month = i + 1;
            break;
        }
    }
    if (month == 0) {
        return false;
    }
    p += 3;
    if (!expect(&p, ' ') || !digits(&p, 4, &year) || !expect(&p, ' ') || !digits(&p, 2, &hour) ||
        !expect(&p, ':') || !digits(&p, 2, &minute) || !expect(&p, ':') || !digits(&p, 2, &second) ||
        !expect(&p, ' ') || strncmp(p, "GMT", 3) != 0) {
        return false;
    }
    p += 3;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
        p++;
    }
    if (*p) {
        return false;
    }
    unsigned mdays = MDAYS[month - 1] + (month == 2 && is_leap(year) ? 1 : 0);
    /* 60 seconds allows a leap second as servers print it. */
    if (day < 1 || (unsigned)day > mdays || hour > 23 || minute > 59 || second > 60) {
        return false;
    }
    *epoch_s = days_from_civil(year, (unsigned)month, (unsigned)day) * 86400 + hour * 3600 + minute * 60 + second;
    return true;
}

int64_t cambot_http_date_offset_ms(int64_t date_s, int64_t sent_mono_ms, int64_t recv_mono_ms) {
    int64_t rtt = recv_mono_ms - sent_mono_ms;
    if (rtt < 0) {
        rtt = 0;
    }
    /* Server time at arrival = Date + 500 ms (truncation) + rtt/2. */
    return date_s * 1000 + 500 + rtt / 2 - recv_mono_ms;
}

static int cmp_i64(const void *a, const void *b) {
    int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
    return (x > y) - (x < y);
}

static int64_t floor_div2(int64_t v) {
    return v >= 0 ? v / 2 : -((-v + 1) / 2);
}

int64_t cambot_median_i64(int64_t *v, size_t n) {
    if (!v || n == 0) {
        return 0;
    }
    qsort(v, n, sizeof *v, cmp_i64);
    if (n % 2) {
        return v[n / 2];
    }
    int64_t a = v[n / 2 - 1], b = v[n / 2];
    /* a + (b - a) / 2 without overflow; b >= a after the sort. */
    return a + floor_div2(b - a);
}

uint32_t cambot_time_http_backoff_s(unsigned attempt) {
    uint32_t wait = 30;
    for (unsigned i = 0; i < attempt && wait < 900; i++) {
        wait *= 2;
    }
    return wait > 900 ? 900 : wait;
}

cambot_time_verdict_t cambot_time_companion_verdict(cambot_time_source_t current, int64_t offset_ms) {
    int64_t off = offset_ms < 0 ? -offset_ms : offset_ms;
    switch (current) {
    case CAMBOT_TIME_NONE:
        return CAMBOT_TIME_APPLY;
    case CAMBOT_TIME_NTP:
        return off > CAMBOT_TIME_NTP_OVERRIDE_MS ? CAMBOT_TIME_APPLY : CAMBOT_TIME_NTP_KEEPS;
    case CAMBOT_TIME_HTTP:
    case CAMBOT_TIME_COMPANION:
        break;
    }
    return off > CAMBOT_TIME_RESET_MS ? CAMBOT_TIME_APPLY : CAMBOT_TIME_CLOSE;
}

const char *cambot_time_verdict_name(cambot_time_verdict_t verdict) {
    switch (verdict) {
    case CAMBOT_TIME_APPLY:
        return "applied";
    case CAMBOT_TIME_CLOSE:
        return "close";
    case CAMBOT_TIME_NTP_KEEPS:
        return "ntp";
    }
    return "close";
}
