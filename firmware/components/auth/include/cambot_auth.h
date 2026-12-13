#pragma once

/* Camera login and API tokens (requirements P-3, X-1 to X-4), without
 * ESP-IDF. The firmware keeps one cambot_auth_state_t in NVS and passes the
 * hash and random functions in, so this file runs in host tests.
 *
 * The admin password is kept only as PBKDF2-HMAC-SHA256 with a random salt.
 * Token values are 128 random bits shown once; only their SHA-256 is kept.
 * Nothing here logs, and no function writes a password or token anywhere
 * except the one out buffer a new token is returned in. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CAMBOT_AUTH_VERSION 1
#define CAMBOT_AUTH_MAX_TOKENS 8
#define CAMBOT_AUTH_NAME_CAP 32 /* names are 1 to 31 bytes */
#define CAMBOT_AUTH_HASH_LEN 32
#define CAMBOT_AUTH_SALT_LEN 16
#define CAMBOT_AUTH_PASSWORD_MIN 10
#define CAMBOT_AUTH_PASSWORD_MAX 64
#define CAMBOT_AUTH_LEGACY_MAX 79 /* the old api_token field, kept for migration */
#define CAMBOT_AUTH_ITERATIONS 10000
#define CAMBOT_AUTH_TOKEN_PREFIX "cbt_"
#define CAMBOT_AUTH_TOKEN_RANDOM 16 /* bytes, written as 32 hex digits */
#define CAMBOT_AUTH_TOKEN_LEN (4 + 2 * CAMBOT_AUTH_TOKEN_RANDOM)
#define CAMBOT_AUTH_TOKEN_CAP (CAMBOT_AUTH_TOKEN_LEN + 1)

/* Rate limit (X-2): the first CAMBOT_AUTH_FREE_FAILURES wrong passwords cost
 * nothing; after that each attempt must wait 1 s, 2 s, 4 s ... up to the cap
 * after the last failure. A success, or a quiet spell of
 * CAMBOT_AUTH_FORGET_MS, clears the count. */
#define CAMBOT_AUTH_FREE_FAILURES 5
#define CAMBOT_AUTH_DELAY_MS 1000
#define CAMBOT_AUTH_DELAY_CAP_MS 60000
#define CAMBOT_AUTH_FORGET_MS (15 * 60 * 1000)

typedef struct {
    uint32_t id;      /* 0 marks an empty slot */
    uint32_t created; /* Unix seconds; 0 when the clock was not set */
    char name[CAMBOT_AUTH_NAME_CAP];
    uint8_t hash[CAMBOT_AUTH_HASH_LEN]; /* SHA-256 of the token value */
} cambot_auth_token_t;

/* Stored as one NVS blob. Fixed size, no pointers. */
typedef struct {
    uint8_t version;
    uint8_t have_password;
    uint8_t reserved[2];
    uint32_t iterations;
    uint8_t salt[CAMBOT_AUTH_SALT_LEN];
    uint8_t password_hash[CAMBOT_AUTH_HASH_LEN];
    uint32_t next_id;
    cambot_auth_token_t tokens[CAMBOT_AUTH_MAX_TOKENS];
} cambot_auth_state_t;

typedef struct {
    void (*sha256)(const uint8_t *data, size_t len, uint8_t out[CAMBOT_AUTH_HASH_LEN]);
    bool (*pbkdf2)(const char *password, const uint8_t *salt, size_t salt_len, uint32_t iterations,
                   uint8_t out[CAMBOT_AUTH_HASH_LEN]);
    void (*random)(uint8_t *out, size_t len);
} cambot_auth_crypto_t;

typedef enum {
    CAMBOT_AUTH_OK = 0,
    CAMBOT_AUTH_SHORT,    /* password under CAMBOT_AUTH_PASSWORD_MIN */
    CAMBOT_AUTH_INVALID,  /* too long, or a character outside printable ASCII without space */
    CAMBOT_AUTH_BAD_NAME, /* token name empty, too long, or with " \ or a control byte */
    CAMBOT_AUTH_FULL,     /* every token slot is used */
    CAMBOT_AUTH_NO_PASSWORD,
    CAMBOT_AUTH_FAILED,   /* hashing failed */
} cambot_auth_err_t;

const char *cambot_auth_err_name(cambot_auth_err_t err);

void cambot_auth_init(cambot_auth_state_t *st);
/* False when st is not a state this code wrote (wrong version, bad slots). */
bool cambot_auth_valid(const cambot_auth_state_t *st);

cambot_auth_err_t cambot_auth_check_password(const char *password);
cambot_auth_err_t cambot_auth_check_name(const char *name);

cambot_auth_err_t cambot_auth_set_password(cambot_auth_state_t *st, const cambot_auth_crypto_t *c,
                                           const char *password);
/* The same without the length and character rules (1 to
 * CAMBOT_AUTH_LEGACY_MAX bytes): for moving a password saved by older
 * firmware, or seeded from secrets.h, into the hashed form. */
cambot_auth_err_t cambot_auth_hash_password(cambot_auth_state_t *st, const cambot_auth_crypto_t *c,
                                            const char *password);
/* Constant-time compare of the derived hash. False when no password is set. */
bool cambot_auth_verify_password(const cambot_auth_state_t *st, const cambot_auth_crypto_t *c,
                                 const char *password);

/* Writes the new value into out (CAMBOT_AUTH_TOKEN_CAP bytes) and its id. */
cambot_auth_err_t cambot_auth_create_token(cambot_auth_state_t *st, const cambot_auth_crypto_t *c,
                                           const char *name, uint32_t created, char *out, uint32_t *id);
/* The id of the token with this value, or 0. Every slot is compared. */
uint32_t cambot_auth_find_token(const cambot_auth_state_t *st, const cambot_auth_crypto_t *c,
                                const char *value);
bool cambot_auth_revoke(cambot_auth_state_t *st, uint32_t id);
void cambot_auth_revoke_all(cambot_auth_state_t *st);
int cambot_auth_token_count(const cambot_auth_state_t *st);
bool cambot_auth_is_token(const char *value); /* has the prefix and the length */

/* The value after "Bearer " in an Authorization header, or NULL. */
const char *cambot_auth_bearer(const char *header);
/* "123" -> 123; 0 for anything else. */
uint32_t cambot_auth_parse_id(const char *text);

/* {"tokens":[{"id":1,"name":"...","created":1765500000,"current":true}]}
 * created is null when unknown. Returns the length, or -1 if cap is too small. */
int cambot_auth_tokens_json(const cambot_auth_state_t *st, uint32_t current, char *out, size_t cap);

typedef struct {
    uint32_t failures;
    int64_t last_fail_ms;
} cambot_auth_limiter_t;

/* Milliseconds to wait before the next attempt is checked; 0 to go ahead. */
int64_t cambot_auth_limiter_wait(cambot_auth_limiter_t *l, int64_t now_ms);
void cambot_auth_limiter_fail(cambot_auth_limiter_t *l, int64_t now_ms);
void cambot_auth_limiter_ok(cambot_auth_limiter_t *l);

#ifdef __cplusplus
}
#endif
