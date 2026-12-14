/* Camera settings without ESP-IDF: field table, validation and seed hash.
 * Tested on the host by test/host/c/test_config.c. */

#include "cambot_config.h"

#include <string.h>

#define FIELD(name, is_secret) \
    { #name, offsetof(cambot_config_t, name), sizeof(((cambot_config_t *)0)->name), is_secret }

static const cambot_config_field_t FIELDS[] = {
    FIELD(wifi_ssid, false),
    FIELD(wifi_password, true),
    FIELD(api_token, true),
    FIELD(registrar_url, false),
    FIELD(tz, false),
    FIELD(orientation, false),
    FIELD(face_mask, false),
    FIELD(face_model, false),
    FIELD(openai_key, true),
    FIELD(anthropic_key, true),
    FIELD(jev_key, true),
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
    if (strcmp(key, "face_mask") == 0) {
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
