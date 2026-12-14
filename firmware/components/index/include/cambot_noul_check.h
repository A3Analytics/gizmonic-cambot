#pragma once

/* Field rules for watch questions ("nouls", requirement P-1), shared by the
 * API (recorder_http.c) and the indexer. Plain C; tested on the host by
 * test/host/c/test_noul_check.c. */

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CAMBOT_NOUL_MAX 8          /* nouls per camera */
#define CAMBOT_NOUL_EXAMPLE_MAX 4  /* example images per noul */
#define CAMBOT_NOUL_NAME_MAX 31    /* name and example id length */
#define CAMBOT_NOUL_LABEL_CAP 96   /* label: under this many bytes */
#define CAMBOT_NOUL_TEXT_CAP 240   /* instructions and box instructions */
#define CAMBOT_NOUL_URL_MAX 299

/* Names and example ids: 1 to 31 of A-Z a-z 0-9 _ -. "test" is not a noul
 * name: POST /api/v1/nouls/test runs a test. */
bool cambot_noul_id_ok(const char *text);
bool cambot_noul_name_ok(const char *text);

/* Non-empty text shorter than cap bytes. */
bool cambot_noul_text_ok(const char *text, size_t cap);

/* "#rrggbb". */
bool cambot_noul_color_ok(const char *text);

/* https://, 12 to 299 bytes, no spaces, quotes or backslashes. */
bool cambot_noul_url_ok(const char *url);

/* "yes" or "no". */
bool cambot_noul_polarity_ok(const char *text);

#ifdef __cplusplus
}
#endif
