/* Camera settings without ESP-IDF: field table, validation and seed hash.
 * Tested on the host by test/host/c/test_config.c. */

#include "cambot_config.h"

#include <string.h>

#define FIELD(name, is_secret, is_seed) \
    { #name, offsetof(cambot_config_t, name), sizeof(((cambot_config_t *)0)->name), is_secret, is_seed }

static const cambot_config_field_t FIELDS[] = {
    FIELD(wifi_ssid, false, true),
    FIELD(wifi_password, true, true),
    FIELD(api_token, true, true),
    FIELD(registrar_url, false, true),
    FIELD(tz, false, true),
    FIELD(orientation, false, true),
    FIELD(face_mask, false, true),
    FIELD(face_model, false, true),
    FIELD(openai_key, true, true),
    FIELD(anthropic_key, true, true),
    FIELD(jev_key, true, true),
    FIELD(name, false, false),
    FIELD(scene, false, false),
    FIELD(idx_active_s, false, false),
    FIELD(idx_idle_s, false, false),
    FIELD(idx_motion, false, false),
    FIELD(caption_model, false, false),
    FIELD(daily_cap, false, false),
    FIELD(idx_keep, false, false),
};

#define FIELD_COUNT (sizeof FIELDS / sizeof FIELDS[0])

const cambot_config_field_t *cambot_config_fields(size_t *count) {
    if (count) {
        *count = FIELD_COUNT;
    }
    return FIELDS;
}

const cambot_config_field_t *cambot_config_field(const char *key) {
    if (!key) {
        return NULL;
    }
    for (size_t i = 0; i < FIELD_COUNT; i++) {
        if (strcmp(FIELDS[i].key, key) == 0) {
            return &FIELDS[i];
        }
    }
    return NULL;
}

void cambot_config_defaults(cambot_config_t *cfg) {
    memset(cfg, 0, sizeof *cfg);
    strcpy(cfg->tz, "UTC");
    strcpy(cfg->orientation, "rotate180"); /* the case holds the sensor upside down */
    strcpy(cfg->face_mask, "on");
    strcpy(cfg->face_model, "accurate");
    strcpy(cfg->idx_active_s, "3");
    strcpy(cfg->idx_idle_s, "60");
    strcpy(cfg->idx_motion, "10");
    strcpy(cfg->caption_model, "gpt-4.1-mini");
    strcpy(cfg->daily_cap, "5000");
    strcpy(cfg->idx_keep, "off");
}

/* Printable ASCII with no spaces: tokens, keys. */
static bool is_token(const char *s) {
    for (; *s; s++) {
        if (*s <= ' ' || *s > '~') {
            return false;
        }
    }
    return true;
}

static bool is_hex(const char *s) {
    for (; *s; s++) {
        char c = *s;
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
            return false;
        }
    }
    return true;
}

/* Printable ASCII, spaces allowed: Wi-Fi passwords. */
static bool is_printable(const char *s) {
    for (; *s; s++) {
        if (*s < ' ' || *s > '~') {
            return false;
        }
    }
    return true;
}

static bool is_tz(const char *s) {
    if (!*s) {
        return false;
    }
    for (; *s; s++) {
        char c = *s;
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '/' ||
                  c == '_' || c == '-' || c == '+';
        if (!ok) {
            return false;
        }
    }
    return true;
}

/* Decimal digits, no sign, no leading zero (except "0"), within [lo, hi]. */
static bool parse_uint(const char *s, long lo, long hi, long *out) {
    long v = 0;
    if (!*s || (s[0] == '0' && s[1])) {
        return false;
    }
    for (; *s; s++) {
        if (*s < '0' || *s > '9' || v > 1000000) {
            return false;
        }
        v = v * 10 + (*s - '0');
    }
    if (v < lo || v > hi) {
        return false;
    }
    if (out) {
        *out = v;
    }
    return true;
}

/* Well-formed UTF-8 with no control characters (tab and newline allowed
 * only when multiline). */
static bool is_text(const char *s, bool multiline) {
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        unsigned c = *p;
        if (c < 0x80) {
            if (c == 0x7f || (c < ' ' && !(multiline && (c == '\n' || c == '\t')))) {
                return false;
            }
            p++;
            continue;
        }
        int more;
        unsigned cp;
        if (c >= 0xc2 && c <= 0xdf) {
            more = 1;
            cp = c & 0x1f;
        } else if (c >= 0xe0 && c <= 0xef) {
            more = 2;
            cp = c & 0x0f;
        } else if (c >= 0xf0 && c <= 0xf4) {
            more = 3;
            cp = c & 0x07;
        } else {
            return false;
        }
        for (int i = 1; i <= more; i++) {
            if ((p[i] & 0xc0) != 0x80) {
                return false;
            }
            cp = (cp << 6) | (p[i] & 0x3f);
        }
        /* Overlong forms, surrogates, and code points past U+10FFFF. */
        if ((more == 2 && cp < 0x800) || (more == 3 && (cp < 0x10000 || cp > 0x10ffff)) ||
            (cp >= 0xd800 && cp <= 0xdfff) || (cp >= 0x80 && cp <= 0x9f)) {
            return false;
        }
        p += more + 1;
    }
    return true;
}

static bool is_model_name(const char *s) {
    if (!*s) {
        return false;
    }
    for (; *s; s++) {
        char c = *s;
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' ||
                  c == '_' || c == ':' || c == '/' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

cambot_config_err_t cambot_config_check(const char *key, const char *value) {
    const cambot_config_field_t *field = cambot_config_field(key);
    if (!field) {
        return CAMBOT_CONFIG_UNKNOWN_KEY;
    }
    if (!value) {
        return CAMBOT_CONFIG_BAD_VALUE;
    }
    size_t len = strlen(value);
    if (len >= field->cap) {
        return CAMBOT_CONFIG_TOO_LONG;
    }
    if (strcmp(key, "wifi_ssid") == 0) {
        /* Empty means not set up yet. SSIDs are bytes; refuse only control
         * characters so they can be logged and shown safely. */
        for (const char *p = value; *p; p++) {
            if ((unsigned char)*p < ' ') {
                return CAMBOT_CONFIG_BAD_VALUE;
            }
        }
        return CAMBOT_CONFIG_OK;
    }
    if (strcmp(key, "wifi_password") == 0) {
        if (len == 0) {
            return CAMBOT_CONFIG_OK;
        }
        if (len == 64) {
            return is_hex(value) ? CAMBOT_CONFIG_OK : CAMBOT_CONFIG_BAD_VALUE;
        }
        return (len >= 8 && len <= 63 && is_printable(value)) ? CAMBOT_CONFIG_OK : CAMBOT_CONFIG_BAD_VALUE;
    }
    if (strcmp(key, "registrar_url") == 0) {
        if (len == 0) {
            return CAMBOT_CONFIG_OK;
        }
        bool scheme = strncmp(value, "http://", 7) == 0 || strncmp(value, "https://", 8) == 0;
        return (scheme && is_token(value)) ? CAMBOT_CONFIG_OK : CAMBOT_CONFIG_BAD_VALUE;
    }
    if (strcmp(key, "tz") == 0) {
        return is_tz(value) ? CAMBOT_CONFIG_OK : CAMBOT_CONFIG_BAD_VALUE;
    }
    if (strcmp(key, "face_mask") == 0 || strcmp(key, "idx_keep") == 0) {
        return strcmp(value, "on") == 0 || strcmp(value, "off") == 0 ? CAMBOT_CONFIG_OK : CAMBOT_CONFIG_BAD_VALUE;
    }
    if (strcmp(key, "face_model") == 0) {
        return strcmp(value, "fast") == 0 || strcmp(value, "accurate") == 0 ? CAMBOT_CONFIG_OK
                                                                            : CAMBOT_CONFIG_BAD_VALUE;
    }
    if (strcmp(key, "orientation") == 0) {
        bool v, m;
        return cambot_orientation_parse(value, &v, &m) ? CAMBOT_CONFIG_OK : CAMBOT_CONFIG_BAD_VALUE;
    }
    if (strcmp(key, "name") == 0) {
        /* Empty means "use the camera id". No leading or trailing space. */
        if (len && (value[0] == ' ' || value[len - 1] == ' ')) {
            return CAMBOT_CONFIG_BAD_VALUE;
        }
        return is_text(value, false) ? CAMBOT_CONFIG_OK : CAMBOT_CONFIG_BAD_VALUE;
    }
    if (strcmp(key, "scene") == 0) {
        return is_text(value, true) ? CAMBOT_CONFIG_OK : CAMBOT_CONFIG_BAD_VALUE;
    }
    if (strcmp(key, "idx_active_s") == 0) {
        return parse_uint(value, 1, 600, NULL) ? CAMBOT_CONFIG_OK : CAMBOT_CONFIG_BAD_VALUE;
    }
    if (strcmp(key, "idx_idle_s") == 0) {
        return parse_uint(value, 0, 86400, NULL) ? CAMBOT_CONFIG_OK : CAMBOT_CONFIG_BAD_VALUE;
    }
    if (strcmp(key, "idx_motion") == 0) {
        return parse_uint(value, 1, 1000, NULL) ? CAMBOT_CONFIG_OK : CAMBOT_CONFIG_BAD_VALUE;
    }
    if (strcmp(key, "daily_cap") == 0) {
        return parse_uint(value, 0, 100000, NULL) ? CAMBOT_CONFIG_OK : CAMBOT_CONFIG_BAD_VALUE;
    }
    if (strcmp(key, "caption_model") == 0) {
        return is_model_name(value) ? CAMBOT_CONFIG_OK : CAMBOT_CONFIG_BAD_VALUE;
    }
    /* api_token and the model keys: empty, or printable without spaces. */
    return is_token(value) ? CAMBOT_CONFIG_OK : CAMBOT_CONFIG_BAD_VALUE;
}

cambot_config_err_t cambot_config_set(cambot_config_t *cfg, const char *key, const char *value) {
    cambot_config_err_t err = cambot_config_check(key, value);
    if (err != CAMBOT_CONFIG_OK) {
        return err;
    }
    const cambot_config_field_t *field = cambot_config_field(key);
    char *dst = (char *)cfg + field->offset;
    memset(dst, 0, field->cap);
    memcpy(dst, value, strlen(value));
    return CAMBOT_CONFIG_OK;
}

const char *cambot_config_get(const cambot_config_t *cfg, const char *key) {
    const cambot_config_field_t *field = cambot_config_field(key);
    return field ? (const char *)cfg + field->offset : NULL;
}

cambot_config_err_t cambot_config_validate(const cambot_config_t *cfg, const char **bad_key) {
    for (size_t i = 0; i < FIELD_COUNT; i++) {
        const char *value = (const char *)cfg + FIELDS[i].offset;
        if (memchr(value, '\0', FIELDS[i].cap) == NULL) {
            if (bad_key) {
                *bad_key = FIELDS[i].key;
            }
            return CAMBOT_CONFIG_TOO_LONG;
        }
        cambot_config_err_t err = cambot_config_check(FIELDS[i].key, value);
        if (err != CAMBOT_CONFIG_OK) {
            if (bad_key) {
                *bad_key = FIELDS[i].key;
            }
            return err;
        }
    }
    return CAMBOT_CONFIG_OK;
}

bool cambot_config_wifi_ready(const cambot_config_t *cfg) {
    return cfg->wifi_ssid[0] != '\0';
}

uint32_t cambot_config_hash(const cambot_config_t *cfg) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < FIELD_COUNT; i++) {
        if (!FIELDS[i].seed) {
            continue;
        }
        const unsigned char *p = (const unsigned char *)cfg + FIELDS[i].offset;
        /* Hash up to and including the terminator so "ab"+"c" != "a"+"bc". */
        size_t n = 0;
        while (n < FIELDS[i].cap - 1 && p[n]) {
            n++;
        }
        n++;
        for (size_t j = 0; j < n; j++) {
            h ^= p[j];
            h *= 16777619u;
        }
    }
    return h;
}

const char *cambot_config_err_name(cambot_config_err_t err) {
    switch (err) {
    case CAMBOT_CONFIG_OK:
        return "ok";
    case CAMBOT_CONFIG_UNKNOWN_KEY:
        return "unknown_key";
    case CAMBOT_CONFIG_TOO_LONG:
        return "too_long";
    case CAMBOT_CONFIG_BAD_VALUE:
        return "bad_value";
    }
    return "unknown";
}

bool cambot_orientation_parse(const char *name, bool *vflip, bool *hmirror) {
    static const struct {
        const char *name;
        bool vflip;
        bool hmirror;
    } TABLE[] = {
        {"normal", false, false},
        {"flip", true, false},
        {"mirror", false, true},
        {"rotate180", true, true},
        /* Read out as rotate180, then turned: see cambot_orientation_turn(). */
        {"rotate90", true, true},
        {"rotate270", true, true},
    };
    if (!name) {
        return false;
    }
    for (size_t i = 0; i < sizeof TABLE / sizeof TABLE[0]; i++) {
        if (strcmp(name, TABLE[i].name) == 0) {
            *vflip = TABLE[i].vflip;
            *hmirror = TABLE[i].hmirror;
            return true;
        }
    }
    return false;
}

long cambot_config_int(const cambot_config_t *cfg, const char *key) {
    static const char *const NUMERIC[] = {"idx_active_s", "idx_idle_s", "idx_motion", "daily_cap"};
    long v;
    for (size_t i = 0; i < sizeof NUMERIC / sizeof NUMERIC[0]; i++) {
        if (key && strcmp(key, NUMERIC[i]) == 0) {
            return parse_uint(cambot_config_get(cfg, key), 0, 1000000, &v) ? v : -1;
        }
    }
    return -1;
}

const char *cambot_config_key_field(const char *api_name) {
    static const char *const MAP[][2] = {
        {"openai", "openai_key"},
        {"anthropic", "anthropic_key"},
        {"jev", "jev_key"},
    };
    for (size_t i = 0; api_name && i < sizeof MAP / sizeof MAP[0]; i++) {
        if (strcmp(api_name, MAP[i][0]) == 0) {
            return MAP[i][1];
        }
    }
    return NULL;
}

bool cambot_config_key_last4(const char *key, char out[5]) {
    out[0] = '\0';
    size_t len = key ? strlen(key) : 0;
    if (len < 16) {
        return false;
    }
    memcpy(out, key + len - 4, 4);
    out[4] = '\0';
    return true;
}

int cambot_orientation_turn(const char *name) {
    if (name && strcmp(name, "rotate90") == 0) {
        return 270;
    }
    return name && strcmp(name, "rotate270") == 0 ? 90 : 0;
}
