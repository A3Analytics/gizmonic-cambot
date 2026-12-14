/* Host checks for the IANA to POSIX time zone table (components/timebase/tz.c). */
#include <stdio.h>
#include <string.h>

#include "cambot_tz.h"

static int failures;
#define CHECK(x)                                                    \
    do {                                                            \
        if (!(x)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); \
            failures++;                                             \
        }                                                           \
    } while (0)

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "dump") == 0) {
        for (size_t i = 0; cambot_tz_name(i); i++) {
            printf("%s\t%s\n", cambot_tz_name(i), cambot_tz_posix(cambot_tz_name(i)));
        }
        return 0;
    }
    CHECK(strcmp(cambot_tz_posix("UTC"), "UTC0") == 0);
    CHECK(strcmp(cambot_tz_posix("America/Los_Angeles"), "PST8PDT,M3.2.0,M11.1.0") == 0);
    CHECK(strcmp(cambot_tz_posix("Europe/London"), "GMT0BST,M3.5.0/1,M10.5.0") == 0);
    CHECK(strcmp(cambot_tz_posix("Asia/Kolkata"), "IST-5:30") == 0);
    CHECK(cambot_tz_posix("Mars/Olympus_Mons") == NULL);
    CHECK(cambot_tz_posix("america/los_angeles") == NULL);
    CHECK(cambot_tz_posix("") == NULL);
    CHECK(cambot_tz_posix(NULL) == NULL);
    /* Sorted, unique, every row has a rule, and no rule uses <...> names. */
    size_t n = 0;
    for (; cambot_tz_name(n); n++) {
        const char *name = cambot_tz_name(n);
        const char *rule = cambot_tz_posix(name);
        CHECK(rule && rule[0]);
        CHECK(rule && !strchr(rule, '<'));
        CHECK(strlen(name) < 64);
        if (n > 0) {
            CHECK(strcmp(cambot_tz_name(n - 1), name) < 0);
        }
    }
    CHECK(n >= 50);
    CHECK(cambot_tz_name(n) == NULL);
    if (failures) {
        fprintf(stderr, "%d failures\n", failures);
        return 1;
    }
    return 0;
}
