#define _GNU_SOURCE /* memmem */
/* Host checks for the login and token logic (P-3, X-1 to X-4). The hashes
 * here are stand-ins: the firmware passes mbedTLS SHA-256 and PBKDF2. Run
 * with "dump" to print a token list for the schema check in test_auth.py. */
#include <stdio.h>
#include <string.h>

#include "cambot_auth.h"

static int failures;
#define CHECK(x)                                                    \
    do {                                                            \
        if (!(x)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); \
            failures++;                                             \
        }                                                           \
    } while (0)

static void mix(const uint8_t *data, size_t len, uint32_t seed, uint8_t out[32]) {
    for (int w = 0; w < 8; w++) {
        uint32_t h = 2166136261u ^ seed ^ (uint32_t)w * 0x9e3779b9u;
        for (size_t i = 0; i < len; i++) {
            h = (h ^ data[i]) * 16777619u;
        }
        memcpy(out + 4 * w, &h, 4);
    }
}

static void fake_sha(const uint8_t *data, size_t len, uint8_t out[32]) {
    mix(data, len, 1, out);
}

static int pbkdf2_calls;
static bool pbkdf2_fail;
static bool fake_pbkdf2(const char *pw, const uint8_t *salt, size_t salt_len, uint32_t iters, uint8_t out[32]) {
    uint8_t buf[128];
    size_t n = strlen(pw);
    memcpy(buf, salt, salt_len);
    memcpy(buf + salt_len, pw, n);
    mix(buf, salt_len + n, iters, out);
    pbkdf2_calls++;
    return !pbkdf2_fail;
}

static uint8_t counter;
static void fake_random(uint8_t *out, size_t len) {
    for (size_t i = 0; i < len; i++) {
        out[i] = (uint8_t)(counter++ * 37 + 11);
    }
}

static const cambot_auth_crypto_t CRYPTO = {fake_sha, fake_pbkdf2, fake_random};

static void test_password_rules(void) {
    CHECK(cambot_auth_check_password("abcdefghij") == CAMBOT_AUTH_OK);
    CHECK(cambot_auth_check_password("abcdefghi") == CAMBOT_AUTH_SHORT);
    CHECK(cambot_auth_check_password("") == CAMBOT_AUTH_SHORT);
    CHECK(cambot_auth_check_password("has a space ok") == CAMBOT_AUTH_INVALID);
    CHECK(cambot_auth_check_password("tab\there-long") == CAMBOT_AUTH_INVALID);
    CHECK(cambot_auth_check_password("caf\xc3\xa9-long-pass") == CAMBOT_AUTH_INVALID);
    CHECK(cambot_auth_check_password(NULL) == CAMBOT_AUTH_INVALID);
    char long_pw[80];
    memset(long_pw, 'x', sizeof long_pw);
    long_pw[64] = '\0';
    CHECK(cambot_auth_check_password(long_pw) == CAMBOT_AUTH_OK);
    long_pw[64] = 'x';
    long_pw[65] = '\0';
    CHECK(cambot_auth_check_password(long_pw) == CAMBOT_AUTH_INVALID);
}

static void test_name_rules(void) {
    CHECK(cambot_auth_check_name("cambot on Matts-MacBook") == CAMBOT_AUTH_OK);
    CHECK(cambot_auth_check_name("") == CAMBOT_AUTH_BAD_NAME);
    CHECK(cambot_auth_check_name("quote\"d") == CAMBOT_AUTH_BAD_NAME);
    CHECK(cambot_auth_check_name("back\\slash") == CAMBOT_AUTH_BAD_NAME);
    CHECK(cambot_auth_check_name("new\nline") == CAMBOT_AUTH_BAD_NAME);
    CHECK(cambot_auth_check_name("0123456789012345678901234567890") == CAMBOT_AUTH_OK);  /* 31 */
    CHECK(cambot_auth_check_name("01234567890123456789012345678901") == CAMBOT_AUTH_BAD_NAME);
}

static void test_password_hash(void) {
    cambot_auth_state_t st;
    cambot_auth_init(&st);
    CHECK(cambot_auth_valid(&st));
    CHECK(!cambot_auth_verify_password(&st, &CRYPTO, "anything-long"));
    CHECK(cambot_auth_set_password(&st, &CRYPTO, "short") == CAMBOT_AUTH_SHORT);
    CHECK(!st.have_password);
    CHECK(cambot_auth_set_password(&st, &CRYPTO, "correct-horse") == CAMBOT_AUTH_OK);
    CHECK(st.have_password && st.iterations == CAMBOT_AUTH_ITERATIONS);
    CHECK(cambot_auth_valid(&st));
    /* Only the hash is kept: the password bytes appear nowhere in the state. */
    CHECK(memmem(&st, sizeof st, "correct-horse", 13) == NULL);
    CHECK(cambot_auth_verify_password(&st, &CRYPTO, "correct-horse"));
    CHECK(!cambot_auth_verify_password(&st, &CRYPTO, "correct-horsf"));
    CHECK(!cambot_auth_verify_password(&st, &CRYPTO, ""));
    /* A new salt each time: the same password gives a different hash. */
    uint8_t first[32];
    memcpy(first, st.password_hash, 32);
    CHECK(cambot_auth_set_password(&st, &CRYPTO, "correct-horse") == CAMBOT_AUTH_OK);
    CHECK(memcmp(first, st.password_hash, 32) != 0);
    CHECK(cambot_auth_verify_password(&st, &CRYPTO, "correct-horse"));
    /* Migration takes an old password the new rules would refuse. */
    CHECK(cambot_auth_hash_password(&st, &CRYPTO, "short") == CAMBOT_AUTH_OK);
    CHECK(cambot_auth_verify_password(&st, &CRYPTO, "short"));
    CHECK(cambot_auth_hash_password(&st, &CRYPTO, "") == CAMBOT_AUTH_INVALID);
    CHECK(cambot_auth_set_password(&st, &CRYPTO, "correct-horse") == CAMBOT_AUTH_OK);
    pbkdf2_fail = true;
    CHECK(cambot_auth_set_password(&st, &CRYPTO, "other-password") == CAMBOT_AUTH_FAILED);
    CHECK(!cambot_auth_verify_password(&st, &CRYPTO, "correct-horse"));
    pbkdf2_fail = false;
    CHECK(cambot_auth_verify_password(&st, &CRYPTO, "correct-horse")); /* unchanged after a failure */
}

static void test_tokens(void) {
    cambot_auth_state_t st;
    cambot_auth_init(&st);
    char a[CAMBOT_AUTH_TOKEN_CAP], b[CAMBOT_AUTH_TOKEN_CAP];
    uint32_t ida = 0, idb = 0;
    CHECK(cambot_auth_create_token(&st, &CRYPTO, "laptop", 1765500000, a, &ida) == CAMBOT_AUTH_OK);
    CHECK(cambot_auth_create_token(&st, &CRYPTO, "mcp", 0, b, &idb) == CAMBOT_AUTH_OK);
    CHECK(ida == 1 && idb == 2);
    CHECK(strlen(a) == CAMBOT_AUTH_TOKEN_LEN && strncmp(a, "cbt_", 4) == 0);
    CHECK(cambot_auth_is_token(a) && cambot_auth_is_token(b));
    CHECK(strcmp(a, b) != 0);
    CHECK(memmem(&st, sizeof st, a, strlen(a)) == NULL); /* only the hash is kept */
    CHECK(cambot_auth_find_token(&st, &CRYPTO, a) == ida);
    CHECK(cambot_auth_find_token(&st, &CRYPTO, b) == idb);
    char wrong[CAMBOT_AUTH_TOKEN_CAP];
    memcpy(wrong, a, sizeof wrong);
    wrong[10] = wrong[10] == 'a' ? 'b' : 'a';
    CHECK(cambot_auth_find_token(&st, &CRYPTO, wrong) == 0);
    CHECK(cambot_auth_find_token(&st, &CRYPTO, "") == 0);
    CHECK(cambot_auth_find_token(&st, &CRYPTO, "cbt_short") == 0);
    CHECK(cambot_auth_find_token(&st, &CRYPTO, "cbt_0123456789ABCDEF0123456789abcdef") == 0);
    CHECK(cambot_auth_create_token(&st, &CRYPTO, "", 0, wrong, &ida) == CAMBOT_AUTH_BAD_NAME);
    CHECK(cambot_auth_token_count(&st) == 2);

    char json[1024];
    int n = cambot_auth_tokens_json(&st, idb, json, sizeof json);
    CHECK(n > 0 && (size_t)n == strlen(json));
    CHECK(strcmp(json, "{\"tokens\":[{\"id\":1,\"name\":\"laptop\",\"created\":1765500000,\"current\":false},"
                       "{\"id\":2,\"name\":\"mcp\",\"created\":null,\"current\":true}]}") == 0);
    CHECK(strstr(json, "cbt_") == NULL);
    CHECK(cambot_auth_tokens_json(&st, 0, json, 20) == -1);

    CHECK(cambot_auth_revoke(&st, 1));
    CHECK(!cambot_auth_revoke(&st, 1));
    CHECK(!cambot_auth_revoke(&st, 0));
    CHECK(cambot_auth_find_token(&st, &CRYPTO, a) == 0);
    CHECK(cambot_auth_find_token(&st, &CRYPTO, b) == 2);

    /* Fill every slot; ids keep counting and are not reused. */
    char t[CAMBOT_AUTH_TOKEN_CAP];
    uint32_t id = 0;
    for (int i = 1; i < CAMBOT_AUTH_MAX_TOKENS; i++) {
        CHECK(cambot_auth_create_token(&st, &CRYPTO, "more", 0, t, &id) == CAMBOT_AUTH_OK);
    }
    CHECK(id == 2 + CAMBOT_AUTH_MAX_TOKENS - 1);
    CHECK(cambot_auth_create_token(&st, &CRYPTO, "one too many", 0, t, &id) == CAMBOT_AUTH_FULL);
    CHECK(cambot_auth_valid(&st));
    n = cambot_auth_tokens_json(&st, 0, json, sizeof json);
    CHECK(n > 0);
    cambot_auth_revoke_all(&st);
    CHECK(cambot_auth_token_count(&st) == 0);
    CHECK(cambot_auth_find_token(&st, &CRYPTO, b) == 0);
    n = cambot_auth_tokens_json(&st, 0, json, sizeof json);
    CHECK(strcmp(json, "{\"tokens\":[]}") == 0);

    /* A state read back from NVS that this code did not write is refused. */
    cambot_auth_state_t bad = st;
    bad.version = 9;
    CHECK(!cambot_auth_valid(&bad));
    bad = st;
    bad.tokens[0].id = 5;
    memset(bad.tokens[0].name, 'x', sizeof bad.tokens[0].name);
    CHECK(!cambot_auth_valid(&bad));
}

static void test_parsing(void) {
    CHECK(strcmp(cambot_auth_bearer("Bearer abc") ? cambot_auth_bearer("Bearer abc") : "", "abc") == 0);
    CHECK(cambot_auth_bearer("Bearer ") == NULL);
    CHECK(cambot_auth_bearer("Basic abc") == NULL);
    CHECK(cambot_auth_bearer(NULL) == NULL);
    CHECK(cambot_auth_parse_id("12") == 12);
    CHECK(cambot_auth_parse_id("0") == 0);
    CHECK(cambot_auth_parse_id("") == 0);
    CHECK(cambot_auth_parse_id("1a") == 0);
    CHECK(cambot_auth_parse_id("-1") == 0);
    CHECK(cambot_auth_parse_id("1234567890") == 0);
}

static void test_limiter(void) {
    cambot_auth_limiter_t l = {0};
    int64_t now = 1000000;
    for (int i = 0; i < CAMBOT_AUTH_FREE_FAILURES; i++) {
        CHECK(cambot_auth_limiter_wait(&l, now) == 0);
        cambot_auth_limiter_fail(&l, now);
    }
    /* After five failures: 1 s, then 2 s, 4 s ... capped. */
    CHECK(cambot_auth_limiter_wait(&l, now) == 1000);
    CHECK(cambot_auth_limiter_wait(&l, now + 400) == 600);
    CHECK(cambot_auth_limiter_wait(&l, now + 1000) == 0);
    now += 1000;
    cambot_auth_limiter_fail(&l, now);
    CHECK(cambot_auth_limiter_wait(&l, now) == 2000);
    now += 2000;
    cambot_auth_limiter_fail(&l, now);
    CHECK(cambot_auth_limiter_wait(&l, now) == 4000);
    for (int i = 0; i < 40; i++) {
        cambot_auth_limiter_fail(&l, now);
    }
    CHECK(cambot_auth_limiter_wait(&l, now) == CAMBOT_AUTH_DELAY_CAP_MS);
    /* A success clears it. */
    cambot_auth_limiter_ok(&l);
    CHECK(cambot_auth_limiter_wait(&l, now) == 0);
    /* So does a quiet spell. */
    for (int i = 0; i < 8; i++) {
        cambot_auth_limiter_fail(&l, now);
    }
    CHECK(cambot_auth_limiter_wait(&l, now) > 0);
    CHECK(cambot_auth_limiter_wait(&l, now + CAMBOT_AUTH_FORGET_MS) == 0);
    CHECK(l.failures == 0);
}

static void dump(void) {
    cambot_auth_state_t st;
    cambot_auth_init(&st);
    char t[CAMBOT_AUTH_TOKEN_CAP];
    uint32_t id;
    cambot_auth_create_token(&st, &CRYPTO, "cambot on laptop", 1765500000, t, &id);
    cambot_auth_create_token(&st, &CRYPTO, "Claude Desktop", 0, t, &id);
    char json[1024];
    cambot_auth_tokens_json(&st, 1, json, sizeof json);
    puts(json);
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "dump") == 0) {
        dump();
        return 0;
    }
    test_password_rules();
    test_name_rules();
    test_password_hash();
    test_tokens();
    test_parsing();
    test_limiter();
    CHECK(strcmp(cambot_auth_err_name(CAMBOT_AUTH_FULL), "full") == 0);
    if (failures) {
        fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    puts("auth ok");
    return 0;
}
