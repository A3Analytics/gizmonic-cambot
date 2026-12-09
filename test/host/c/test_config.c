#include "cambot_config.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;

#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                \
        }                                                              \
    } while (0)

static void test_fields(void) {
    size_t count = 0;
    const cambot_config_field_t *fields = cambot_config_fields(&count);
    CHECK(count == 8);
    for (size_t i = 0; i < count; i++) {
        /* NVS keys are at most 15 characters. */
        CHECK(strlen(fields[i].key) <= 15);
        CHECK(cambot_config_field(fields[i].key) == &fields[i]);
    }
    CHECK(cambot_config_field("nope") == NULL);
    CHECK(cambot_config_field(NULL) == NULL);
    CHECK(cambot_config_field("wifi_password")->secret);
    CHECK(cambot_config_field("api_token")->secret);
    CHECK(cambot_config_field("openai_key")->secret);
    CHECK(!cambot_config_field("wifi_ssid")->secret);
    CHECK(!cambot_config_field("tz")->secret);
}

static void test_defaults_are_valid_and_not_ready(void) {
    cambot_config_t cfg;
    memset(&cfg, 0xAA, sizeof cfg);
    cambot_config_defaults(&cfg);
    const char *bad = NULL;
    CHECK(cambot_config_validate(&cfg, &bad) == CAMBOT_CONFIG_OK);
    CHECK(strcmp(cfg.tz, "UTC") == 0);
    CHECK(cfg.api_token[0] == '\0');
    CHECK(!cambot_config_wifi_ready(&cfg));
}

static void test_wifi_password_rules(void) {
    CHECK(cambot_config_check("wifi_password", "") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("wifi_password", "1234567") == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(cambot_config_check("wifi_password", "12345678") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("wifi_password", "with spaces ok") == CAMBOT_CONFIG_OK);
    char hex[65];
    memset(hex, 'a', 64);
    hex[64] = '\0';
    CHECK(cambot_config_check("wifi_password", hex) == CAMBOT_CONFIG_OK);
    hex[10] = 'z';
    CHECK(cambot_config_check("wifi_password", hex) == CAMBOT_CONFIG_BAD_VALUE);
    char long_pw[70];
    memset(long_pw, 'x', 65);
    long_pw[65] = '\0';
    CHECK(cambot_config_check("wifi_password", long_pw) == CAMBOT_CONFIG_TOO_LONG);
    CHECK(cambot_config_check("wifi_password", "tab\there!") == CAMBOT_CONFIG_BAD_VALUE);
}

static void test_ssid_rules(void) {
    CHECK(cambot_config_check("wifi_ssid", "Lab IoT") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("wifi_ssid", "") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("wifi_ssid", "a\nb") == CAMBOT_CONFIG_BAD_VALUE);
    char ssid[34];
    memset(ssid, 's', 32);
    ssid[32] = '\0';
    CHECK(cambot_config_check("wifi_ssid", ssid) == CAMBOT_CONFIG_OK);
    ssid[32] = 's';
    ssid[33] = '\0';
    CHECK(cambot_config_check("wifi_ssid", ssid) == CAMBOT_CONFIG_TOO_LONG);
}

static void test_other_rules(void) {
    CHECK(cambot_config_check("registrar_url", "") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("registrar_url", "http://10.0.0.2:8765/api/register") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("registrar_url", "https://example.org/r") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("registrar_url", "ftp://x") == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(cambot_config_check("registrar_url", "http://a b") == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(cambot_config_check("tz", "America/Los_Angeles") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("tz", "Etc/GMT+5") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("tz", "") == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(cambot_config_check("tz", "PST8PDT,M3.2.0") == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(cambot_config_check("api_token", "") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("api_token", "abc-123_XYZ") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("api_token", "has space") == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(cambot_config_check("openai_key", "sk-test") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("jev_key", "bad\x7f") == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(cambot_config_check("nope", "x") == CAMBOT_CONFIG_UNKNOWN_KEY);
    CHECK(cambot_config_check("tz", NULL) == CAMBOT_CONFIG_BAD_VALUE);
}

static void test_set_and_get(void) {
    cambot_config_t cfg;
    cambot_config_defaults(&cfg);
    CHECK(cambot_config_set(&cfg, "wifi_ssid", "Lab IoT") == CAMBOT_CONFIG_OK);
    CHECK(strcmp(cambot_config_get(&cfg, "wifi_ssid"), "Lab IoT") == 0);
    CHECK(cambot_config_wifi_ready(&cfg));
    /* A rejected value leaves the old one in place. */
    CHECK(cambot_config_set(&cfg, "tz", "bad zone") == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(strcmp(cfg.tz, "UTC") == 0);
    /* A shorter value clears the tail of the longer one. */
    CHECK(cambot_config_set(&cfg, "api_token", "longer-token-value") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_set(&cfg, "api_token", "short") == CAMBOT_CONFIG_OK);
    CHECK(strcmp(cfg.api_token, "short") == 0);
    CHECK(cfg.api_token[6] == '\0' && cfg.api_token[10] == '\0');
    CHECK(cambot_config_get(&cfg, "nope") == NULL);
}

static void test_validate_names_first_bad_field(void) {
    cambot_config_t cfg;
    cambot_config_defaults(&cfg);
    strcpy(cfg.wifi_password, "short");
    strcpy(cfg.tz, "");
    const char *bad = NULL;
    CHECK(cambot_config_validate(&cfg, &bad) == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(bad && strcmp(bad, "wifi_password") == 0);
    /* An unterminated field (corrupt storage) is caught, not overrun. */
    cambot_config_defaults(&cfg);
    memset(cfg.registrar_url, 'h', sizeof cfg.registrar_url);
    bad = NULL;
    CHECK(cambot_config_validate(&cfg, &bad) == CAMBOT_CONFIG_TOO_LONG);
    CHECK(bad && strcmp(bad, "registrar_url") == 0);
}

static void test_hash(void) {
    cambot_config_t a, b;
    cambot_config_defaults(&a);
    cambot_config_defaults(&b);
    CHECK(cambot_config_hash(&a) == cambot_config_hash(&b));
    /* Bytes after the terminator do not matter. */
    b.openai_key[50] = 'x';
    CHECK(cambot_config_hash(&a) == cambot_config_hash(&b));
    cambot_config_set(&b, "openai_key", "k");
    CHECK(cambot_config_hash(&a) != cambot_config_hash(&b));
    /* Moving a character between adjacent fields changes the hash. */
    cambot_config_defaults(&a);
    cambot_config_defaults(&b);
    cambot_config_set(&a, "wifi_ssid", "ab");
    cambot_config_set(&b, "wifi_ssid", "a");
    cambot_config_set(&b, "wifi_password", "");
    CHECK(cambot_config_hash(&a) != cambot_config_hash(&b));
}

int main(void) {
    test_fields();
    test_defaults_are_valid_and_not_ready();
    test_wifi_password_rules();
    test_ssid_rules();
    test_other_rules();
    test_set_and_get();
    test_validate_names_first_bad_field();
    test_hash();
    CHECK(strcmp(cambot_config_err_name(CAMBOT_CONFIG_TOO_LONG), "too_long") == 0);
    if (failures) {
        fprintf(stderr, "%d failures\n", failures);
        return 1;
    }
    return 0;
}
