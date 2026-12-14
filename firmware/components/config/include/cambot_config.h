#pragma once

/* Camera settings: Wi-Fi, API token, registrar URL, time zone, image
 * orientation, face masking and model keys.
 *
 * The struct, the field table, validation and the seed hash are plain C with
 * no ESP-IDF calls (cambot_config.c), so they run in host unit tests. Storage
 * in NVS is in config_nvs.c. Setup over Bluetooth and the admin page will
 * write these settings; until then a build may seed them from secrets.h.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Bump when a stored field changes meaning or size; config_nvs.c migrates. */
#define CAMBOT_CONFIG_VERSION 1

typedef struct {
    char wifi_ssid[33];      /* 1 to 32 bytes */
    char wifi_password[65];  /* empty (open), 8 to 63 characters, or 64 hex */
    char api_token[80];      /* Bearer token for the camera API; empty denies all */
    char registrar_url[128]; /* empty, or http(s)://... */
    char tz[64];             /* IANA zone, for example America/Los_Angeles */
    char orientation[12];    /* normal, flip, mirror or rotate180 */
    char face_mask[4];       /* on or off: mask faces in frames that leave the camera */
    char face_model[10];     /* fast or accurate; read at boot */
    char openai_key[200];
    char anthropic_key[200];
    char jev_key[200];
} cambot_config_t;

typedef struct {
    const char *key;   /* NVS key and API name, at most 15 characters */
    size_t offset;     /* into cambot_config_t */
    size_t cap;        /* buffer size including the terminator */
    bool secret;       /* never logged or returned by the API */
} cambot_config_field_t;

typedef enum {
    CAMBOT_CONFIG_OK = 0,
    CAMBOT_CONFIG_UNKNOWN_KEY,
    CAMBOT_CONFIG_TOO_LONG,
    CAMBOT_CONFIG_BAD_VALUE,
} cambot_config_err_t;

/* Every field, in a fixed order. */
const cambot_config_field_t *cambot_config_fields(size_t *count);
const cambot_config_field_t *cambot_config_field(const char *key);

/* Empty strings everywhere, tz "UTC", orientation "rotate180" (how the case
 * holds the board), face_mask "on"
 * and face_model "accurate". */
void cambot_config_defaults(cambot_config_t *cfg);

/* Check one value for a field. Does not change cfg. */
cambot_config_err_t cambot_config_check(const char *key, const char *value);

/* Check then copy one value into cfg. cfg is unchanged on error. */
cambot_config_err_t cambot_config_set(cambot_config_t *cfg, const char *key, const char *value);

const char *cambot_config_get(const cambot_config_t *cfg, const char *key);

/* Check every field. On error, *bad_key names the first bad field. */
cambot_config_err_t cambot_config_validate(const cambot_config_t *cfg, const char **bad_key);

/* True when there is an SSID to join. */
bool cambot_config_wifi_ready(const cambot_config_t *cfg);

/* FNV-1a over every field, used to tell whether secrets.h changed since the
 * camera was last seeded from it. */
uint32_t cambot_config_hash(const cambot_config_t *cfg);

const char *cambot_config_err_name(cambot_config_err_t err);

/* How the sensor should read out the image, for a camera mounted upside down
 * or seen in a mirror:
 *   normal     no change
 *   flip       vertical flip only (the picture is also mirror-imaged)
 *   mirror     left and right swapped
 *   rotate180  both, which turns the picture half a turn; the default,
 *              because the case holds the board upside down
 * Returns false and leaves the outputs alone for any other name. */
bool cambot_orientation_parse(const char *name, bool *vflip, bool *hmirror);

#ifdef __cplusplus
}
#endif
