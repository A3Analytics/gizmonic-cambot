/* Watch question field rules. See cambot_noul_check.h. */

#include "cambot_noul_check.h"

#include <string.h>

bool cambot_noul_id_ok(const char *text) {
    if (!text || !text[0]) {
        return false;
    }
    size_t length = strlen(text);
    if (length > CAMBOT_NOUL_NAME_MAX) {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        char ch = text[i];
        if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_' ||
              ch == '-')) {
            return false;
        }
    }
    return true;
}

bool cambot_noul_name_ok(const char *text) {
    return cambot_noul_id_ok(text) && strcmp(text, "test") != 0;
}

bool cambot_noul_text_ok(const char *text, size_t cap) {
    return text && text[0] && strlen(text) < cap;
}

bool cambot_noul_color_ok(const char *text) {
    if (!text || text[0] != '#' || strlen(text) != 7) {
        return false;
    }
    for (int i = 1; i < 7; i++) {
        char ch = text[i];
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F'))) {
            return false;
        }
    }
    return true;
}

bool cambot_noul_url_ok(const char *url) {
    if (!url || strncmp(url, "https://", 8) != 0) {
        return false;
    }
    size_t length = strlen(url);
    if (length < 12 || length > CAMBOT_NOUL_URL_MAX) {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        unsigned char ch = (unsigned char)url[i];
        if (ch <= ' ' || ch == '"' || ch == '\\' || ch == 0x7f) {
            return false;
        }
    }
    return true;
}

bool cambot_noul_polarity_ok(const char *text) {
    return text && (strcmp(text, "yes") == 0 || strcmp(text, "no") == 0);
}
