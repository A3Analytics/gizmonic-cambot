/* Camera login and API tokens without ESP-IDF. Tested on the host by
 * test/host/c/test_auth.c. */

#define _POSIX_C_SOURCE 200809L /* strnlen under -std=c11 on glibc */

#include "cambot_auth.h"

#include <stdio.h>
#include <string.h>

static const char *const ERR_NAMES[] = {"ok", "short", "invalid", "bad_name", "full", "no_password", "failed"};

const char *cambot_auth_err_name(cambot_auth_err_t err) {
    return (unsigned)err < sizeof ERR_NAMES / sizeof ERR_NAMES[0] ? ERR_NAMES[err] : "?";
}

static void wipe(void *p, size_t n) {
    volatile uint8_t *v = p;
    while (n--) {
        *v++ = 0;
    }
}

static bool same(const uint8_t *a, const uint8_t *b, size_t n) {
    unsigned diff = 0;
    for (size_t i = 0; i < n; i++) {
        diff |= (unsigned)(a[i] ^ b[i]);
    }
    return diff == 0;
}

void cambot_auth_init(cambot_auth_state_t *st) {
    memset(st, 0, sizeof *st);
    st->version = CAMBOT_AUTH_VERSION;
    st->next_id = 1;
}

bool cambot_auth_valid(const cambot_auth_state_t *st) {
    if (st->version != CAMBOT_AUTH_VERSION || st->have_password > 1 || st->next_id == 0) {
        return false;
    }
    if (st->have_password && st->iterations == 0) {
        return false;
    }
    for (int i = 0; i < CAMBOT_AUTH_MAX_TOKENS; i++) {
        const cambot_auth_token_t *t = &st->tokens[i];
        if (t->id && (memchr(t->name, '\0', sizeof t->name) == NULL || cambot_auth_check_name(t->name))) {
            return false;
        }
    }
    return true;
}

cambot_auth_err_t cambot_auth_check_password(const char *password) {
    if (!password) {
        return CAMBOT_AUTH_INVALID;
    }
    size_t n = strnlen(password, CAMBOT_AUTH_PASSWORD_MAX + 1);
    if (n > CAMBOT_AUTH_PASSWORD_MAX) {
        return CAMBOT_AUTH_INVALID;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned char ch = (unsigned char)password[i];
        if (ch <= 0x20 || ch >= 0x7f) {
            return CAMBOT_AUTH_INVALID;
        }
    }
    return n < CAMBOT_AUTH_PASSWORD_MIN ? CAMBOT_AUTH_SHORT : CAMBOT_AUTH_OK;
}

cambot_auth_err_t cambot_auth_check_name(const char *name) {
    if (!name) {
        return CAMBOT_AUTH_BAD_NAME;
    }
    size_t n = strnlen(name, CAMBOT_AUTH_NAME_CAP);
    if (n == 0 || n >= CAMBOT_AUTH_NAME_CAP) {
        return CAMBOT_AUTH_BAD_NAME;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned char ch = (unsigned char)name[i];
        if (ch < 0x20 || ch >= 0x7f || ch == '"' || ch == '\\') {
            return CAMBOT_AUTH_BAD_NAME;
        }
    }
    return CAMBOT_AUTH_OK;
}

cambot_auth_err_t cambot_auth_set_password(cambot_auth_state_t *st, const cambot_auth_crypto_t *c,
                                           const char *password) {
    cambot_auth_err_t err = cambot_auth_check_password(password);
    return err != CAMBOT_AUTH_OK ? err : cambot_auth_hash_password(st, c, password);
}

cambot_auth_err_t cambot_auth_hash_password(cambot_auth_state_t *st, const cambot_auth_crypto_t *c,
                                            const char *password) {
    if (!password || !password[0] || strnlen(password, CAMBOT_AUTH_LEGACY_MAX + 1) > CAMBOT_AUTH_LEGACY_MAX) {
        return CAMBOT_AUTH_INVALID;
    }
    uint8_t salt[CAMBOT_AUTH_SALT_LEN];
    uint8_t hash[CAMBOT_AUTH_HASH_LEN];
    c->random(salt, sizeof salt);
    if (!c->pbkdf2(password, salt, sizeof salt, CAMBOT_AUTH_ITERATIONS, hash)) {
        wipe(hash, sizeof hash);
        return CAMBOT_AUTH_FAILED;
    }
    memcpy(st->salt, salt, sizeof salt);
    memcpy(st->password_hash, hash, sizeof hash);
    st->iterations = CAMBOT_AUTH_ITERATIONS;
    st->have_password = 1;
    wipe(hash, sizeof hash);
    return CAMBOT_AUTH_OK;
}

bool cambot_auth_verify_password(const cambot_auth_state_t *st, const cambot_auth_crypto_t *c,
                                 const char *password) {
    if (!st->have_password || !password || strnlen(password, CAMBOT_AUTH_LEGACY_MAX + 1) > CAMBOT_AUTH_LEGACY_MAX) {
        return false;
    }
    uint8_t hash[CAMBOT_AUTH_HASH_LEN];
    bool ok = c->pbkdf2(password, st->salt, sizeof st->salt, st->iterations, hash) &&
              same(hash, st->password_hash, sizeof hash);
    wipe(hash, sizeof hash);
    return ok;
}

bool cambot_auth_is_token(const char *value) {
    if (!value || strncmp(value, CAMBOT_AUTH_TOKEN_PREFIX, 4) != 0 ||
        strnlen(value, CAMBOT_AUTH_TOKEN_CAP) != CAMBOT_AUTH_TOKEN_LEN) {
        return false;
    }
    for (int i = 4; i < CAMBOT_AUTH_TOKEN_LEN; i++) {
        char ch = value[i];
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) {
            return false;
        }
    }
    return true;
}

cambot_auth_err_t cambot_auth_create_token(cambot_auth_state_t *st, const cambot_auth_crypto_t *c,
                                           const char *name, uint32_t created, char *out, uint32_t *id) {
    if (cambot_auth_check_name(name) != CAMBOT_AUTH_OK) {
        return CAMBOT_AUTH_BAD_NAME;
    }
    cambot_auth_token_t *slot = NULL;
    for (int i = 0; i < CAMBOT_AUTH_MAX_TOKENS && !slot; i++) {
        if (st->tokens[i].id == 0) {
            slot = &st->tokens[i];
        }
    }
    if (!slot) {
        return CAMBOT_AUTH_FULL;
    }
    static const char hex[] = "0123456789abcdef";
    uint8_t raw[CAMBOT_AUTH_TOKEN_RANDOM];
    c->random(raw, sizeof raw);
    memcpy(out, CAMBOT_AUTH_TOKEN_PREFIX, 4);
    for (int i = 0; i < CAMBOT_AUTH_TOKEN_RANDOM; i++) {
        out[4 + 2 * i] = hex[raw[i] >> 4];
        out[5 + 2 * i] = hex[raw[i] & 15];
    }
    out[CAMBOT_AUTH_TOKEN_LEN] = '\0';
    wipe(raw, sizeof raw);
    memset(slot, 0, sizeof *slot);
    c->sha256((const uint8_t *)out, CAMBOT_AUTH_TOKEN_LEN, slot->hash);
    snprintf(slot->name, sizeof slot->name, "%s", name);
    slot->created = created;
    slot->id = st->next_id++;
    if (st->next_id == 0) {
        st->next_id = 1;
    }
    *id = slot->id;
    return CAMBOT_AUTH_OK;
}

uint32_t cambot_auth_find_token(const cambot_auth_state_t *st, const cambot_auth_crypto_t *c,
                                const char *value) {
    if (!cambot_auth_is_token(value)) {
        return 0;
    }
    uint8_t hash[CAMBOT_AUTH_HASH_LEN];
    c->sha256((const uint8_t *)value, CAMBOT_AUTH_TOKEN_LEN, hash);
    uint32_t found = 0;
    for (int i = 0; i < CAMBOT_AUTH_MAX_TOKENS; i++) {
        bool hit = same(hash, st->tokens[i].hash, sizeof hash);
        if (hit && st->tokens[i].id) {
            found = st->tokens[i].id;
        }
    }
    wipe(hash, sizeof hash);
    return found;
}

bool cambot_auth_revoke(cambot_auth_state_t *st, uint32_t id) {
    for (int i = 0; id && i < CAMBOT_AUTH_MAX_TOKENS; i++) {
        if (st->tokens[i].id == id) {
            memset(&st->tokens[i], 0, sizeof st->tokens[i]);
            return true;
        }
    }
    return false;
}

void cambot_auth_revoke_all(cambot_auth_state_t *st) {
    memset(st->tokens, 0, sizeof st->tokens);
}

int cambot_auth_token_count(const cambot_auth_state_t *st) {
    int n = 0;
    for (int i = 0; i < CAMBOT_AUTH_MAX_TOKENS; i++) {
        n += st->tokens[i].id != 0;
    }
    return n;
}

const char *cambot_auth_bearer(const char *header) {
    if (!header || strncmp(header, "Bearer ", 7) != 0 || header[7] == '\0') {
        return NULL;
    }
    return header + 7;
}

uint32_t cambot_auth_parse_id(const char *text) {
    if (!text || !*text || strlen(text) > 9) {
        return 0;
    }
    uint32_t v = 0;
    for (const char *p = text; *p; p++) {
        if (*p < '0' || *p > '9') {
            return 0;
        }
        v = v * 10 + (uint32_t)(*p - '0');
    }
    return v;
}

int cambot_auth_tokens_json(const cambot_auth_state_t *st, uint32_t current, char *out, size_t cap) {
    size_t used = 0;
    int n = snprintf(out, cap, "{\"tokens\":[");
    if (n < 0 || (size_t)n >= cap) {
        return -1;
    }
    used = (size_t)n;
    bool first = true;
    for (int i = 0; i < CAMBOT_AUTH_MAX_TOKENS; i++) {
        const cambot_auth_token_t *t = &st->tokens[i];
        if (!t->id) {
            continue;
        }
        char created[16];
        if (t->created) {
            snprintf(created, sizeof created, "%u", (unsigned)t->created);
        } else {
            snprintf(created, sizeof created, "null");
        }
        /* check_name keeps quotes, backslashes and control bytes out of names. */
        n = snprintf(out + used, cap - used, "%s{\"id\":%u,\"name\":\"%s\",\"created\":%s,\"current\":%s}",
                     first ? "" : ",", (unsigned)t->id, t->name, created, t->id == current ? "true" : "false");
        if (n < 0 || (size_t)n >= cap - used) {
            return -1;
        }
        used += (size_t)n;
        first = false;
    }
    n = snprintf(out + used, cap - used, "]}");
    if (n < 0 || (size_t)n >= cap - used) {
        return -1;
    }
    return (int)(used + (size_t)n);
}

int64_t cambot_auth_limiter_wait(cambot_auth_limiter_t *l, int64_t now_ms) {
    if (l->failures && now_ms - l->last_fail_ms >= CAMBOT_AUTH_FORGET_MS) {
        l->failures = 0;
    }
    if (l->failures < CAMBOT_AUTH_FREE_FAILURES) {
        return 0;
    }
    uint32_t extra = l->failures - CAMBOT_AUTH_FREE_FAILURES;
    int64_t delay = extra >= 6 ? CAMBOT_AUTH_DELAY_CAP_MS : (int64_t)CAMBOT_AUTH_DELAY_MS << extra;
    if (delay > CAMBOT_AUTH_DELAY_CAP_MS) {
        delay = CAMBOT_AUTH_DELAY_CAP_MS;
    }
    int64_t wait = l->last_fail_ms + delay - now_ms;
    return wait > 0 ? wait : 0;
}

void cambot_auth_limiter_fail(cambot_auth_limiter_t *l, int64_t now_ms) {
    if (l->failures < UINT32_MAX) {
        l->failures++;
    }
    l->last_fail_ms = now_ms;
}

void cambot_auth_limiter_ok(cambot_auth_limiter_t *l) {
    l->failures = 0;
    l->last_fail_ms = 0;
}
