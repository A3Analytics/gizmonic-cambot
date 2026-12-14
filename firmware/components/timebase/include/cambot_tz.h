#pragma once

/* IANA time zone names the camera knows, and the POSIX TZ rule newlib needs
 * for each (newlib has no zoneinfo database). Plain C; tested on the host by
 * test/host/c/test_tz.c. */

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The POSIX TZ string for an IANA name, or NULL when the zone is not in the
 * table. "UTC" and "Etc/UTC" are known. */
const char *cambot_tz_posix(const char *iana);

/* The i-th known IANA name, in a fixed order; NULL past the end. */
const char *cambot_tz_name(size_t i);

#ifdef __cplusplus
}
#endif
