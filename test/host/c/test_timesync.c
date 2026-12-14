/* Host checks for the clock decisions in components/timebase/timesync.c (P-4). */
#include <stdio.h>
#include <string.h>

#include "cambot_timesync.h"

static int failures;
#define CHECK(x)                                                    \
    do {                                                            \
        if (!(x)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); \
            failures++;                                             \
        }                                                           \
    } while (0)

static void date_parse(void) {
    int64_t t = 0;
    CHECK(cambot_http_date_parse("Sun, 06 Nov 1994 08:49:37 GMT", &t) && t == 784111777);
    CHECK(cambot_http_date_parse("  Mon, 14 Dec 2026 18:30:05 GMT\r\n", &t) && t == 1797273005);
    CHECK(cambot_http_date_parse("Thu, 01 Jan 1970 00:00:00 GMT", &t) && t == 0);
    CHECK(cambot_http_date_parse("Tue, 29 Feb 2028 12:00:00 GMT", &t) && t == 1835438400);
    CHECK(cambot_http_date_parse("Sat, 31 Dec 2016 23:59:60 GMT", &t)); /* leap second as printed */
    t = 42;
    CHECK(!cambot_http_date_parse("Fri, 29 Feb 2027 12:00:00 GMT", &t) && t == 42); /* not a leap year */
    CHECK(!cambot_http_date_parse("Sun, 06 Nov 1994 08:49:37 UTC", &t));
    CHECK(!cambot_http_date_parse("Sunday, 06-Nov-94 08:49:37 GMT", &t)); /* RFC 850: refused */
    CHECK(!cambot_http_date_parse("Sun Nov  6 08:49:37 1994", &t));      /* asctime: refused */
    CHECK(!cambot_http_date_parse("Sun, 6 Nov 1994 08:49:37 GMT", &t));
    CHECK(!cambot_http_date_parse("Sun, 06 Foo 1994 08:49:37 GMT", &t));
    CHECK(!cambot_http_date_parse("Sun, 06 Nov 1994 24:00:00 GMT", &t));
    CHECK(!cambot_http_date_parse("Sun, 06 Nov 1994 08:49:37 GMT x", &t));
    CHECK(!cambot_http_date_parse("Sun, 00 Nov 1994 08:49:37 GMT", &t));
    CHECK(!cambot_http_date_parse("", &t));
    CHECK(!cambot_http_date_parse(NULL, &t));
    CHECK(!cambot_http_date_parse("Sun, 06 Nov 1994 08:49:37 GMT", NULL));
    CHECK(!cambot_http_date_parse("Sun, 06 Nov 1994 08:49:3", &t));
}

static void offsets_and_median(void) {
    /* Sent at 10 000 ms, answered at 10 200 ms: half the trip plus half a second. */
    CHECK(cambot_http_date_offset_ms(1797273005, 10000, 10200) == 1797273005LL * 1000 + 500 + 100 - 10200);
    /* A clock that ran backwards counts as no round trip. */
    CHECK(cambot_http_date_offset_ms(100, 500, 400) == 100000 + 500 - 400);

    int64_t one[] = {7};
    CHECK(cambot_median_i64(one, 1) == 7);
    int64_t three[] = {900, -5, 30};
    CHECK(cambot_median_i64(three, 3) == 30);
    CHECK(three[0] == -5 && three[2] == 900);
    int64_t two[] = {10, 13};
    CHECK(cambot_median_i64(two, 2) == 11);
    int64_t neg[] = {-10, -13};
    CHECK(cambot_median_i64(neg, 2) == -12);
    int64_t big[] = {INT64_MAX, INT64_MAX - 2};
    CHECK(cambot_median_i64(big, 2) == INT64_MAX - 1);
    int64_t outlier[] = {1797273005500LL, 1797273006100LL, 1000};
    CHECK(cambot_median_i64(outlier, 3) == 1797273005500LL);
    CHECK(cambot_median_i64(NULL, 0) == 0);
}

static void backoff(void) {
    CHECK(cambot_time_http_backoff_s(0) == 30);
    CHECK(cambot_time_http_backoff_s(1) == 60);
    CHECK(cambot_time_http_backoff_s(4) == 480);
    CHECK(cambot_time_http_backoff_s(5) == 900);
    CHECK(cambot_time_http_backoff_s(500) == 900);
}

static void plausible_and_names(void) {
    CHECK(!cambot_time_plausible(0));
    CHECK(!cambot_time_plausible(CAMBOT_TIME_FLOOR_S - 1));
    CHECK(cambot_time_plausible(CAMBOT_TIME_FLOOR_S));
    CHECK(cambot_time_plausible(1797273005));
    CHECK(!cambot_time_plausible(CAMBOT_TIME_CEILING_S));
    CHECK(strcmp(cambot_time_source_name(CAMBOT_TIME_NONE), "none") == 0);
    CHECK(strcmp(cambot_time_source_name(CAMBOT_TIME_NTP), "ntp") == 0);
    CHECK(strcmp(cambot_time_source_name(CAMBOT_TIME_HTTP), "http") == 0);
    CHECK(strcmp(cambot_time_source_name(CAMBOT_TIME_COMPANION), "companion") == 0);
    CHECK(strcmp(cambot_time_source_name((cambot_time_source_t)99), "none") == 0);
}

static void companion_verdict(void) {
    /* An unset clock takes any value. */
    CHECK(cambot_time_companion_verdict(CAMBOT_TIME_NONE, 0) == CAMBOT_TIME_APPLY);
    CHECK(cambot_time_companion_verdict(CAMBOT_TIME_NONE, -1) == CAMBOT_TIME_APPLY);
    /* HTTP or companion time: replaced when off by more than a second. */
    CHECK(cambot_time_companion_verdict(CAMBOT_TIME_HTTP, 1000) == CAMBOT_TIME_CLOSE);
    CHECK(cambot_time_companion_verdict(CAMBOT_TIME_HTTP, -1001) == CAMBOT_TIME_APPLY);
    CHECK(cambot_time_companion_verdict(CAMBOT_TIME_COMPANION, 400) == CAMBOT_TIME_CLOSE);
    CHECK(cambot_time_companion_verdict(CAMBOT_TIME_COMPANION, 5000) == CAMBOT_TIME_APPLY);
    /* NTP time: kept unless a minute out. */
    CHECK(cambot_time_companion_verdict(CAMBOT_TIME_NTP, 30000) == CAMBOT_TIME_NTP_KEEPS);
    CHECK(cambot_time_companion_verdict(CAMBOT_TIME_NTP, -60000) == CAMBOT_TIME_NTP_KEEPS);
    CHECK(cambot_time_companion_verdict(CAMBOT_TIME_NTP, -60001) == CAMBOT_TIME_APPLY);
    CHECK(strcmp(cambot_time_verdict_name(CAMBOT_TIME_APPLY), "applied") == 0);
    CHECK(strcmp(cambot_time_verdict_name(CAMBOT_TIME_CLOSE), "close") == 0);
    CHECK(strcmp(cambot_time_verdict_name(CAMBOT_TIME_NTP_KEEPS), "ntp") == 0);
}

int main(void) {
    date_parse();
    offsets_and_median();
    backoff();
    plausible_and_names();
    companion_verdict();
    if (failures) {
        fprintf(stderr, "%d failures\n", failures);
        return 1;
    }
    puts("timesync ok");
    return 0;
}
