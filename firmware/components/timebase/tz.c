/* IANA zone to POSIX TZ rule. The rules are the footer lines of the tzdata
 * zone files current in December 2026, with numeric abbreviations ("<-03>") replaced by letters,
 * which every newlib version parses. Add a zone by adding a row; keep the
 * table sorted by name for the list the API returns. */

#include "cambot_tz.h"

#include <string.h>

typedef struct {
    const char *name;
    const char *posix;
} zone_t;

#define US_EAST "EST5EDT,M3.2.0,M11.1.0"
#define US_CENTRAL "CST6CDT,M3.2.0,M11.1.0"
#define US_MOUNTAIN "MST7MDT,M3.2.0,M11.1.0"
#define US_PACIFIC "PST8PDT,M3.2.0,M11.1.0"
#define EU_CENTRAL "CET-1CEST,M3.5.0,M10.5.0/3"
#define EU_EAST "EET-2EEST,M3.5.0/3,M10.5.0/4"

static const zone_t ZONES[] = {
    {"Africa/Cairo", "EET-2EEST,M4.5.5/0,M10.5.4/24"},
    {"Africa/Johannesburg", "SAST-2"},
    {"Africa/Lagos", "WAT-1"},
    {"Africa/Nairobi", "EAT-3"},
    {"America/Anchorage", "AKST9AKDT,M3.2.0,M11.1.0"},
    {"America/Argentina/Buenos_Aires", "ART3"},
    {"America/Bogota", "COT5"},
    {"America/Chicago", US_CENTRAL},
    {"America/Denver", US_MOUNTAIN},
    {"America/Detroit", US_EAST},
    {"America/Edmonton", "CST6"}, /* permanent daylight time from November 2026 */
    {"America/Halifax", "AST4ADT,M3.2.0,M11.1.0"},
    {"America/Los_Angeles", US_PACIFIC},
    {"America/Mexico_City", "CST6"},
    {"America/New_York", US_EAST},
    {"America/Phoenix", "MST7"},
    {"America/Santiago", "CLT4CLST,M9.1.6/24,M4.1.6/24"},
    {"America/Sao_Paulo", "BRT3"},
    {"America/St_Johns", "NST3:30NDT,M3.2.0,M11.1.0"},
    {"America/Toronto", US_EAST},
    {"America/Vancouver", "MST7"}, /* permanent daylight time from November 2026 */
    {"Asia/Bangkok", "ICT-7"},
    {"Asia/Dubai", "GST-4"},
    {"Asia/Hong_Kong", "HKT-8"},
    {"Asia/Jakarta", "WIB-7"},
    {"Asia/Jerusalem", "IST-2IDT,M3.4.4/26,M10.5.0"},
    {"Asia/Kolkata", "IST-5:30"},
    {"Asia/Manila", "PST-8"},
    {"Asia/Seoul", "KST-9"},
    {"Asia/Shanghai", "CST-8"},
    {"Asia/Singapore", "SGT-8"},
    {"Asia/Taipei", "CST-8"},
    {"Asia/Tokyo", "JST-9"},
    {"Australia/Adelaide", "ACST-9:30ACDT,M10.1.0,M4.1.0/3"},
    {"Australia/Brisbane", "AEST-10"},
    {"Australia/Melbourne", "AEST-10AEDT,M10.1.0,M4.1.0/3"},
    {"Australia/Perth", "AWST-8"},
    {"Australia/Sydney", "AEST-10AEDT,M10.1.0,M4.1.0/3"},
    {"Etc/UTC", "UTC0"},
    {"Europe/Amsterdam", EU_CENTRAL},
    {"Europe/Athens", EU_EAST},
    {"Europe/Berlin", EU_CENTRAL},
    {"Europe/Brussels", EU_CENTRAL},
    {"Europe/Copenhagen", EU_CENTRAL},
    {"Europe/Dublin", "IST-1GMT0,M10.5.0,M3.5.0/1"},
    {"Europe/Helsinki", EU_EAST},
    {"Europe/Istanbul", "TRT-3"},
    {"Europe/Lisbon", "WET0WEST,M3.5.0/1,M10.5.0"},
    {"Europe/London", "GMT0BST,M3.5.0/1,M10.5.0"},
    {"Europe/Madrid", EU_CENTRAL},
    {"Europe/Moscow", "MSK-3"},
    {"Europe/Oslo", EU_CENTRAL},
    {"Europe/Paris", EU_CENTRAL},
    {"Europe/Prague", EU_CENTRAL},
    {"Europe/Rome", EU_CENTRAL},
    {"Europe/Stockholm", EU_CENTRAL},
    {"Europe/Vienna", EU_CENTRAL},
    {"Europe/Warsaw", EU_CENTRAL},
    {"Europe/Zurich", EU_CENTRAL},
    {"Pacific/Auckland", "NZST-12NZDT,M9.5.0,M4.1.0/3"},
    {"Pacific/Honolulu", "HST10"},
    {"UTC", "UTC0"},
};

#define ZONE_COUNT (sizeof ZONES / sizeof ZONES[0])

const char *cambot_tz_posix(const char *iana) {
    if (!iana) {
        return NULL;
    }
    for (size_t i = 0; i < ZONE_COUNT; i++) {
        if (strcmp(ZONES[i].name, iana) == 0) {
            return ZONES[i].posix;
        }
    }
    return NULL;
}

const char *cambot_tz_name(size_t i) {
    return i < ZONE_COUNT ? ZONES[i].name : NULL;
}
