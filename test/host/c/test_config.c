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
    CHECK(count == 19);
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
    CHECK(strcmp(cfg.orientation, "rotate180") == 0);
    CHECK(strcmp(cfg.face_mask, "on") == 0);
    CHECK(strcmp(cfg.face_model, "accurate") == 0);
    CHECK(strcmp(cfg.idx_keep, "off") == 0);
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

static void test_settings_page_fields(void) {
    cambot_config_t cfg;
    cambot_config_defaults(&cfg);
    CHECK(strcmp(cfg.idx_active_s, "3") == 0 && strcmp(cfg.idx_idle_s, "60") == 0);
    CHECK(strcmp(cfg.caption_model, "gpt-4.1-mini") == 0 && strcmp(cfg.daily_cap, "5000") == 0);
    CHECK(cfg.name[0] == '\0' && cfg.scene[0] == '\0');
    CHECK(cambot_config_int(&cfg, "idx_active_s") == 3);
    CHECK(cambot_config_int(&cfg, "idx_idle_s") == 60);
    CHECK(cambot_config_int(&cfg, "idx_motion") == 10);
    CHECK(cambot_config_int(&cfg, "daily_cap") == 5000);
    CHECK(cambot_config_int(&cfg, "tz") == -1);
    CHECK(cambot_config_int(&cfg, NULL) == -1);

    /* name: UTF-8 text, no control characters, no edge spaces, under 32 bytes. */
    CHECK(cambot_config_check("name", "") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("name", "Bench 3 \xc3\xa9tag\xc3\xa8re") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("name", "Hood \"A\"") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("name", " lead") == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(cambot_config_check("name", "trail ") == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(cambot_config_check("name", "a\nb") == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(cambot_config_check("name", "bad \xc3") == CAMBOT_CONFIG_BAD_VALUE);      /* cut short */
    CHECK(cambot_config_check("name", "\xc0\xaf") == CAMBOT_CONFIG_BAD_VALUE);      /* overlong */
    CHECK(cambot_config_check("name", "\xed\xa0\x80") == CAMBOT_CONFIG_BAD_VALUE); /* surrogate */
    CHECK(cambot_config_check("name", "\xc2\x85") == CAMBOT_CONFIG_BAD_VALUE);      /* C1 control */
    CHECK(cambot_config_check("name", "\x7f") == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(cambot_config_check("name", "\xf0\x9f\x93\xb7 cam") == CAMBOT_CONFIG_OK); /* emoji */
    CHECK(cambot_config_check("name", "0123456789012345678901234567890") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("name", "01234567890123456789012345678901") == CAMBOT_CONFIG_TOO_LONG);
    /* scene: may span lines, at most 400 bytes. */
    CHECK(cambot_config_check("scene", "Liquid handler deck.\nWatch the tip rack.") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("scene", "bell\a") == CAMBOT_CONFIG_BAD_VALUE);
    char long_scene[402];
    memset(long_scene, 'x', 401);
    long_scene[401] = '\0';
    CHECK(cambot_config_check("scene", long_scene) == CAMBOT_CONFIG_TOO_LONG);
    long_scene[400] = '\0';
    CHECK(cambot_config_check("scene", long_scene) == CAMBOT_CONFIG_OK);
    /* Numbers: plain decimal, in range. */
    CHECK(cambot_config_check("idx_active_s", "1") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("idx_active_s", "600") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("idx_active_s", "0") == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(cambot_config_check("idx_active_s", "601") == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(cambot_config_check("idx_active_s", "03") == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(cambot_config_check("idx_active_s", "-3") == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(cambot_config_check("idx_active_s", "") == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(cambot_config_check("idx_active_s", "3s") == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(cambot_config_check("idx_idle_s", "0") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("idx_idle_s", "86400") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("idx_idle_s", "86401") == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(cambot_config_check("idx_motion", "1000") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("idx_motion", "1001") == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(cambot_config_check("daily_cap", "0") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("daily_cap", "100000") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("daily_cap", "100001") == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(cambot_config_check("daily_cap", "9999999") == CAMBOT_CONFIG_TOO_LONG);
    CHECK(cambot_config_check("caption_model", "gpt-4.1-mini") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("caption_model", "ft:gpt-4o:org/x_1") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("caption_model", "") == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(cambot_config_check("caption_model", "gpt 4") == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(cambot_config_check("caption_model", "a\"b") == CAMBOT_CONFIG_BAD_VALUE);

    /* The settings page fields are not seeded from secrets.h, so changing
     * them does not make a dev build re-seed the camera. */
    cambot_config_t a, b;
    cambot_config_defaults(&a);
    cambot_config_defaults(&b);
    cambot_config_set(&b, "name", "Bench 3");
    cambot_config_set(&b, "scene", "deck");
    cambot_config_set(&b, "daily_cap", "10");
    CHECK(cambot_config_hash(&a) == cambot_config_hash(&b));
    CHECK(!cambot_config_field("name")->seed && cambot_config_field("tz")->seed);

    /* Model keys: API names, and the last four only for long keys. */
    CHECK(strcmp(cambot_config_key_field("openai"), "openai_key") == 0);
    CHECK(strcmp(cambot_config_key_field("anthropic"), "anthropic_key") == 0);
    CHECK(strcmp(cambot_config_key_field("jev"), "jev_key") == 0);
    CHECK(cambot_config_key_field("openai_key") == NULL);
    CHECK(cambot_config_key_field(NULL) == NULL);
    char last4[5] = "zzzz";
    CHECK(!cambot_config_key_last4("fifteen-chars-x", last4) && last4[0] == '\0');
    CHECK(!cambot_config_key_last4("", last4) && last4[0] == '\0');
    CHECK(!cambot_config_key_last4(NULL, last4) && last4[0] == '\0');
    CHECK(cambot_config_key_last4("sk-proj-0123456789abWXYZ", last4) && strcmp(last4, "WXYZ") == 0);
    CHECK(cambot_config_field("openai_key")->secret && cambot_config_field("jev_key")->secret);
}

static void test_orientation(void) {
    bool v = true, m = true;
    CHECK(cambot_orientation_parse("normal", &v, &m) && !v && !m);
    CHECK(cambot_orientation_parse("flip", &v, &m) && v && !m);
    CHECK(cambot_orientation_parse("mirror", &v, &m) && !v && m);
    CHECK(cambot_orientation_parse("rotate180", &v, &m) && v && m);
    /* The sensor half of a quarter turn is rotate180; the rest adds up. */
    v = m = false;
    CHECK(cambot_orientation_parse("rotate90", &v, &m) && v && m);
    CHECK((180 + cambot_orientation_turn("rotate90")) % 360 == 90);
    v = m = false;
    CHECK(cambot_orientation_parse("rotate270", &v, &m) && v && m);
    CHECK((180 + cambot_orientation_turn("rotate270")) % 360 == 270);
    CHECK(cambot_orientation_turn("rotate180") == 0 && cambot_orientation_turn("normal") == 0);
    CHECK(cambot_orientation_turn(NULL) == 0);
    v = false;
    m = true;
    CHECK(!cambot_orientation_parse("rotate45", &v, &m) && !v && m);
    CHECK(!cambot_orientation_parse("", &v, &m));
    CHECK(!cambot_orientation_parse(NULL, &v, &m));
    CHECK(!cambot_config_field("orientation")->secret);
    CHECK(cambot_config_check("orientation", "rotate180") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("orientation", "Rotate180") == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(cambot_config_check("orientation", "") == CAMBOT_CONFIG_BAD_VALUE);

    cambot_config_t cfg;
    cambot_config_defaults(&cfg);
    CHECK(cambot_config_set(&cfg, "orientation", "upside") == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(strcmp(cfg.orientation, "rotate180") == 0);
    CHECK(cambot_config_set(&cfg, "orientation", "flip") == CAMBOT_CONFIG_OK);
    CHECK(strcmp(cambot_config_get(&cfg, "orientation"), "flip") == 0);
}

static void test_keep_indexing_setting(void) {
    CHECK(cambot_config_check("idx_keep", "on") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("idx_keep", "off") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("idx_keep", "") == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(cambot_config_check("idx_keep", "1") == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(!cambot_config_field("idx_keep")->secret);
    CHECK(!cambot_config_field("idx_keep")->seed);
}

static void test_face_settings(void) {
    CHECK(cambot_config_check("face_mask", "on") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("face_mask", "off") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("face_mask", "") == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(cambot_config_check("face_mask", "yes") == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(cambot_config_check("face_model", "fast") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("face_model", "accurate") == CAMBOT_CONFIG_OK);
    CHECK(cambot_config_check("face_model", "accurate22") == CAMBOT_CONFIG_TOO_LONG);
    CHECK(cambot_config_check("face_model", "best") == CAMBOT_CONFIG_BAD_VALUE);
    CHECK(!cambot_config_field("face_mask")->secret);
    CHECK(!cambot_config_field("face_model")->secret);
}

int main(void) {
    test_fields();
    test_defaults_are_valid_and_not_ready();
    test_wifi_password_rules();
    test_keep_indexing_setting();
    test_ssid_rules();
    test_other_rules();
    test_set_and_get();
    test_validate_names_first_bad_field();
    test_hash();
    test_settings_page_fields();
    test_orientation();
    test_face_settings();
    CHECK(strcmp(cambot_config_err_name(CAMBOT_CONFIG_TOO_LONG), "too_long") == 0);
    if (failures) {
        fprintf(stderr, "%d failures\n", failures);
        return 1;
    }
    return 0;
}
