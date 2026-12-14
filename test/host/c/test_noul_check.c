/* Host checks for the watch question field rules (components/index/noul_check.c). */
#include <stdio.h>
#include <string.h>

#include "cambot_noul_check.h"

static int failures;
#define CHECK(x)                                                    \
    do {                                                            \
        if (!(x)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); \
            failures++;                                             \
        }                                                           \
    } while (0)

int main(void) {
    CHECK(cambot_noul_id_ok("tip_present"));
    CHECK(cambot_noul_id_ok("A-9_z"));
    CHECK(cambot_noul_id_ok("test")); /* fine as an example id */
    CHECK(!cambot_noul_name_ok("test")); /* reserved for POST /api/v1/nouls/test */
    CHECK(cambot_noul_name_ok("tests"));
    CHECK(cambot_noul_id_ok("0123456789012345678901234567890"));
    CHECK(!cambot_noul_id_ok("01234567890123456789012345678901"));
    CHECK(!cambot_noul_id_ok(""));
    CHECK(!cambot_noul_id_ok(NULL));
    CHECK(!cambot_noul_id_ok("tip present"));
    CHECK(!cambot_noul_id_ok("tip/../x"));
    CHECK(!cambot_noul_id_ok("tip.jpg"));
    CHECK(!cambot_noul_name_ok(NULL));

    CHECK(cambot_noul_text_ok("Is a tip on the pipette?", CAMBOT_NOUL_TEXT_CAP));
    CHECK(!cambot_noul_text_ok("", CAMBOT_NOUL_TEXT_CAP));
    CHECK(!cambot_noul_text_ok(NULL, CAMBOT_NOUL_TEXT_CAP));
    char text[CAMBOT_NOUL_TEXT_CAP + 1];
    memset(text, 'x', sizeof text);
    text[CAMBOT_NOUL_TEXT_CAP - 1] = '\0';
    CHECK(cambot_noul_text_ok(text, CAMBOT_NOUL_TEXT_CAP));
    text[CAMBOT_NOUL_TEXT_CAP - 1] = 'x';
    text[CAMBOT_NOUL_TEXT_CAP] = '\0';
    CHECK(!cambot_noul_text_ok(text, CAMBOT_NOUL_TEXT_CAP));

    CHECK(cambot_noul_color_ok("#16a34a"));
    CHECK(cambot_noul_color_ok("#FFFFFF"));
    CHECK(!cambot_noul_color_ok("16a34a"));
    CHECK(!cambot_noul_color_ok("#16a34"));
    CHECK(!cambot_noul_color_ok("#16a34g"));
    CHECK(!cambot_noul_color_ok(NULL));

    CHECK(cambot_noul_url_ok("https://hooks.example.com/x"));
    CHECK(!cambot_noul_url_ok("http://hooks.example.com/x"));
    CHECK(!cambot_noul_url_ok("https://a.b"));
    CHECK(!cambot_noul_url_ok("https://hooks.example.com/a b"));
    CHECK(!cambot_noul_url_ok("https://hooks.example.com/\"x"));
    CHECK(!cambot_noul_url_ok("https://hooks.example.com/\\x"));
    CHECK(!cambot_noul_url_ok(NULL));
    char url[CAMBOT_NOUL_URL_MAX + 2];
    memset(url, 'a', sizeof url);
    memcpy(url, "https://", 8);
    url[CAMBOT_NOUL_URL_MAX] = '\0';
    CHECK(cambot_noul_url_ok(url));
    url[CAMBOT_NOUL_URL_MAX] = 'a';
    url[CAMBOT_NOUL_URL_MAX + 1] = '\0';
    CHECK(!cambot_noul_url_ok(url));

    CHECK(cambot_noul_polarity_ok("yes") && cambot_noul_polarity_ok("no"));
    CHECK(!cambot_noul_polarity_ok("Yes") && !cambot_noul_polarity_ok("") && !cambot_noul_polarity_ok(NULL));
    if (failures) {
        fprintf(stderr, "%d failures\n", failures);
        return 1;
    }
    return 0;
}
