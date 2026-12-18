#pragma once

/* Camera settings: Wi-Fi, API token, registrar URL, time zone, image
 * orientation, face masking, model keys, and the companion's settings page
 * (P-1): display name, scene description and indexing.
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
    char orientation[12];    /* a name cambot_orientation_parse() knows */
    char face_mask[4];       /* on or off: mask faces in frames that leave the camera */
    char face_model[10];     /* fast or accurate; read at boot */
    char openai_key[200];
    char anthropic_key[200];
    char jev_key[200];
    /* Settings page (P-1, I-1). Not seeded from secrets.h. */
    char name[32];           /* display name; empty means the camera id */
    char scene[401];         /* what the camera watches, for the caption prompt */
    char idx_active_s[6];    /* keyframe every N s while there is motion, 1 to 600 */
    char idx_idle_s[6];      /* and every N s without motion, 0 (never) to 86400 */
    char idx_motion[5];      /* motion score (per mille) that counts as motion, 1 to 1000 */
    char caption_model[48];  /* OpenAI model for captions */
    char daily_cap[7];       /* indexed frames per UTC day, 0 to 100000 */
    char idx_keep[4];        /* on or off: turn captions and watch back on at boot as they were last set */
} cambot_config_t;

typedef struct {
    const char *key;   /* NVS key and API name, at most 15 characters */
    size_t offset;     /* into cambot_config_t */
    size_t cap;        /* buffer size including the terminator */
    bool secret;       /* never logged or returned by the API */
    bool seed;         /* set from secrets.h, so part of the seed hash */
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
 * holds the board), face_mask "on", face_model "accurate", and indexing:
 * keyframes every 3 s with motion and 60 s without, motion at 10 per mille,
 * captions by gpt-4.1-mini, at most 5000 indexed frames a day, and idx_keep
 * "off" (the indexing switches boot off). */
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

/* FNV-1a over the fields secrets.h seeds, used to tell whether secrets.h
 * changed since the camera was last seeded from it. */
uint32_t cambot_config_hash(const cambot_config_t *cfg);

const char *cambot_config_err_name(cambot_config_err_t err);

/* A numeric field (idx_active_s, idx_idle_s, idx_motion, daily_cap) as an
 * int; -1 for any other field or a value that does not parse. */
long cambot_config_int(const cambot_config_t *cfg, const char *key);

/* The model key fields as the API names them: "openai", "anthropic", "jev".
 * Returns the config field name, or NULL for an unknown name. */
const char *cambot_config_key_field(const char *api_name);

/* The last four characters of a key, for display (P-2): copied into out (5
 * bytes) only when the key is at least 16 characters long, so a short key is
 * never mostly shown. Returns false, with out empty, otherwise. */
bool cambot_config_key_last4(const char *key, char out[5]);

/* How the sensor should read out the image, for a camera mounted upside down
 * or seen in a mirror:
 *   normal     no change
 *   flip       vertical flip only (the picture is also mirror-imaged)
 *   mirror     left and right swapped
 *   rotate180  both, which turns the picture half a turn; the default,
 *              because the case holds the board upside down
 *   rotate90   a quarter turn clockwise, for a camera mounted on its side
 *   rotate270  a quarter turn anticlockwise
 * The sensor cannot do a quarter turn. For those two it reads out as
 * rotate180 and cambot_orientation_turn() gives the rest, which is applied to
 * frames as they leave the camera. So footage recorded with the default is
 * also turned when the owner picks one of them later.
 * Returns false and leaves the outputs alone for any other name. */
bool cambot_orientation_parse(const char *name, bool *vflip, bool *hmirror);

/* Clockwise degrees still to turn after the sensor: 0, 90 or 270. */
int cambot_orientation_turn(const char *name);

#ifdef __cplusplus
}
#endif
