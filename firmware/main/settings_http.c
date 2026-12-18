/* Settings (P-1), model keys (P-2) and the time zone list. See
 * settings_http.h. Key values are write-only: no response, log line or
 * console line ever holds one (X-4); reads say only whether each key is set
 * and, for keys of 16 characters or more, the last four. */

#include "settings_http.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "auth_http.h"
#include "cJSON.h"
#include "cambot_config_nvs.h"
#include "cambot_privacy.h"
#include "cambot_recorder.h"
#include "cambot_time.h"
#include "cambot_tz.h"

static cambot_settings_ops_t ops;

static esp_err_t json_reply(httpd_req_t *req, const char *status, const char *body) {
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, body);
}

static esp_err_t unauthorized(httpd_req_t *req) {
    httpd_resp_set_status(req, "401 Unauthorized");
    return httpd_resp_sendstr(req, "unauthorized\n");
}

/* {"error":code,"field":field}. Field names are fixed strings from this file. */
static esp_err_t field_error(httpd_req_t *req, const char *status, const char *code, const char *field) {
    char body[128];
    if (field) {
        snprintf(body, sizeof body, "{\"error\":\"%s\",\"field\":\"%s\"}", code, field);
    } else {
        snprintf(body, sizeof body, "{\"error\":\"%s\"}", code);
    }
    return json_reply(req, status, body);
}

static esp_err_t send_cjson(httpd_req_t *req, cJSON *root) {
    char *printed = root ? cJSON_PrintUnformatted(root) : NULL;
    cJSON_Delete(root);
    if (!printed) {
        return field_error(req, "500 Internal Server Error", "reply", NULL);
    }
    esp_err_t err = json_reply(req, "200 OK", printed);
    free(printed);
    return err;
}

/* Read a body of at most cap - 1 bytes into a heap buffer. */
static char *read_body(httpd_req_t *req, size_t cap) {
    if (req->content_len <= 0 || (size_t)req->content_len >= cap) {
        return NULL;
    }
    char *buf = malloc(cap);
    if (buf && !cambot_auth_read_body(req, buf, cap)) {
        free(buf);
        buf = NULL;
    }
    return buf;
}

void cambot_settings_apply_indexing(const cambot_config_t *cfg) {
    static cambot_index_settings_t s;
    memset(&s, 0, sizeof s);
    snprintf(s.scene, sizeof s.scene, "%s", cfg->scene);
    snprintf(s.caption_model, sizeof s.caption_model, "%s", cfg->caption_model);
    s.daily_cap = (int)cambot_config_int(cfg, "daily_cap");
    s.active_s = (int)cambot_config_int(cfg, "idx_active_s");
    s.idle_s = (int)cambot_config_int(cfg, "idx_idle_s");
    s.motion_min = (int)cambot_config_int(cfg, "idx_motion");
    cambot_indexer_configure(&s);
    cambot_indexer_set_keys(cfg->openai_key, cfg->jev_key);
    cambot_indexer_keep_on(strcmp(cfg->idx_keep, "on") == 0);
}

/* ---- Settings ---- */

static cJSON *settings_json(void) {
    const cambot_config_t *c = ops.config;
    cJSON *root = cJSON_CreateObject();
    cJSON *idx = cJSON_CreateObject();
    if (!root || !idx) {
        cJSON_Delete(root);
        cJSON_Delete(idx);
        return NULL;
    }
    cJSON_AddStringToObject(root, "id", ops.camera_id);
    cJSON_AddStringToObject(root, "name", c->name);
    cJSON_AddStringToObject(root, "tz", c->tz);
    cJSON_AddStringToObject(root, "scene", c->scene);
    cJSON_AddStringToObject(root, "orientation", c->orientation);
    cJSON_AddStringToObject(root, "face_mask", c->face_mask);
    cJSON_AddStringToObject(root, "face_model", c->face_model);
    cJSON_AddStringToObject(root, "face_model_active", ops.face_model_active);
    cJSON_AddBoolToObject(root, "restart_needed", strcmp(c->face_model, ops.face_model_active) != 0);
    cJSON_AddBoolToObject(idx, "enabled", cambot_indexer_enabled());
    cJSON_AddBoolToObject(idx, "watch", cambot_jev_enabled());
    cJSON_AddBoolToObject(idx, "keep_on", strcmp(c->idx_keep, "on") == 0);
    cJSON_AddNumberToObject(idx, "active_s", (double)cambot_config_int(c, "idx_active_s"));
    cJSON_AddNumberToObject(idx, "idle_s", (double)cambot_config_int(c, "idx_idle_s"));
    cJSON_AddNumberToObject(idx, "motion_min", (double)cambot_config_int(c, "idx_motion"));
    cJSON_AddStringToObject(idx, "caption_model", c->caption_model);
    cJSON_AddNumberToObject(idx, "daily_cap", (double)cambot_config_int(c, "daily_cap"));
    cJSON_AddItemToObject(root, "indexing", idx);
    return root;
}

static esp_err_t settings_get(httpd_req_t *req) {
    if (!ops.authorized(req)) {
        return unauthorized(req);
    }
    return send_cjson(req, settings_json());
}

/* A string setting from body into next. */
static bool take_string(cJSON *body, const char *api, const char *field, cambot_config_t *next, const char **bad) {
    cJSON *item = cJSON_GetObjectItem(body, api);
    if (!item) {
        return true;
    }
    if (!cJSON_IsString(item) || cambot_config_set(next, field, item->valuestring) != CAMBOT_CONFIG_OK) {
        *bad = api;
        return false;
    }
    return true;
}

/* An integer setting, stored as its decimal text. */
static bool take_int(cJSON *obj, const char *api, const char *field, cambot_config_t *next, const char **bad) {
    cJSON *item = cJSON_GetObjectItem(obj, api);
    if (!item) {
        return true;
    }
    char text[16];
    double v = cJSON_IsNumber(item) ? item->valuedouble : -1;
    if (!(v >= 0 && v <= 1e6) || floor(v) != v) {
        *bad = api;
        return false;
    }
    snprintf(text, sizeof text, "%ld", (long)v);
    if (cambot_config_set(next, field, text) != CAMBOT_CONFIG_OK) {
        *bad = api;
        return false;
    }
    return true;
}

static bool only_known(cJSON *obj, const char *const *known, size_t n, const char **bad) {
    cJSON *item = NULL;
    cJSON_ArrayForEach(item, obj) {
        bool ok = false;
        for (size_t i = 0; i < n && !ok; i++) {
            ok = strcmp(item->string, known[i]) == 0;
        }
        if (!ok) {
            *bad = item->string;
            return false;
        }
    }
    return true;
}

/* POST /api/v1/settings: any subset of the fields GET returns, except id,
 * face_model_active and restart_needed. Everything is checked before
 * anything changes; one bad field changes nothing. */
static esp_err_t settings_post(httpd_req_t *req) {
    static const char *const TOP[] = {"name", "tz", "scene", "orientation", "face_mask", "face_model", "indexing"};
    static const char *const IDX[] = {"enabled", "watch", "keep_on", "active_s", "idle_s", "motion_min",
                                      "caption_model", "daily_cap"};
    if (!ops.authorized(req)) {
        return unauthorized(req);
    }
    char *raw = read_body(req, 2048);
    cJSON *body = raw ? cJSON_Parse(raw) : NULL;
    free(raw);
    if (!cJSON_IsObject(body)) {
        cJSON_Delete(body);
        return field_error(req, "400 Bad Request", "body", NULL);
    }
    static cambot_config_t next;
    next = *ops.config;
    const char *bad = NULL;
    const char *unknown = NULL;
    cJSON *idx = cJSON_GetObjectItem(body, "indexing");
    cJSON *enabled = idx ? cJSON_GetObjectItem(idx, "enabled") : NULL;
    cJSON *watch = idx ? cJSON_GetObjectItem(idx, "watch") : NULL;
    cJSON *keep = idx ? cJSON_GetObjectItem(idx, "keep_on") : NULL;
    bool ok = only_known(body, TOP, sizeof TOP / sizeof TOP[0], &unknown) &&
              (!idx || (cJSON_IsObject(idx) && only_known(idx, IDX, sizeof IDX / sizeof IDX[0], &unknown)));
    if (!ok) {
        /* Echo the unknown name only if it is short and plain. Copy it out
         * before the body (which owns the string) is freed. */
        char name[32] = "";
        bool plain = unknown && strlen(unknown) < sizeof name &&
                     strspn(unknown, "abcdefghijklmnopqrstuvwxyz_0123456789") == strlen(unknown);
        if (plain) {
            snprintf(name, sizeof name, "%s", unknown);
        }
        cJSON_Delete(body);
        return field_error(req, "400 Bad Request", "unknown", plain ? name : NULL);
    }
    ok = take_string(body, "name", "name", &next, &bad) && take_string(body, "tz", "tz", &next, &bad) &&
         take_string(body, "scene", "scene", &next, &bad) &&
         take_string(body, "orientation", "orientation", &next, &bad) &&
         take_string(body, "face_mask", "face_mask", &next, &bad) &&
         take_string(body, "face_model", "face_model", &next, &bad);
    if (ok && idx) {
        ok = take_int(idx, "active_s", "idx_active_s", &next, &bad) &&
             take_int(idx, "idle_s", "idx_idle_s", &next, &bad) &&
             take_int(idx, "motion_min", "idx_motion", &next, &bad) &&
             take_int(idx, "daily_cap", "daily_cap", &next, &bad) &&
             take_string(idx, "caption_model", "caption_model", &next, &bad);
        if (ok && enabled && !cJSON_IsBool(enabled)) {
            ok = false;
            bad = "enabled";
        }
        if (ok && watch && !cJSON_IsBool(watch)) {
            ok = false;
            bad = "watch";
        }
        if (ok && keep && !cJSON_IsBool(keep)) {
            ok = false;
            bad = "keep_on";
        }
        if (ok && keep) {
            cambot_config_set(&next, "idx_keep", cJSON_IsTrue(keep) ? "on" : "off");
        }
    }
    /* The camera has no zoneinfo; only zones in its table are accepted. */
    if (ok && strcmp(next.tz, ops.config->tz) != 0 && !cambot_tz_posix(next.tz)) {
        ok = false;
        bad = "tz";
    }
    bool turn_on = cJSON_IsTrue(enabled), turn_off = cJSON_IsFalse(enabled);
    bool watch_on = cJSON_IsTrue(watch), watch_off = cJSON_IsFalse(watch);
    cJSON_Delete(body);
    if (!ok) {
        return field_error(req, "400 Bad Request", "invalid", bad);
    }
    bool orientation_changed = strcmp(next.orientation, ops.config->orientation) != 0;
    if (orientation_changed && !ops.apply_orientation(next.orientation)) {
        return field_error(req, "503 Service Unavailable", "sensor", "orientation");
    }
    if (memcmp(&next, ops.config, sizeof next) != 0) {
        esp_err_t err = cambot_config_save(&next);
        if (err != ESP_OK) {
            if (orientation_changed) {
                ops.apply_orientation(ops.config->orientation);
            }
            return field_error(req, "500 Internal Server Error", "store", NULL);
        }
    }
    bool tz_changed = strcmp(next.tz, ops.config->tz) != 0;
    bool mask_changed = strcmp(next.face_mask, ops.config->face_mask) != 0;
    *ops.config = next;
    memset(&next, 0, sizeof next); /* it held the keys too */
    if (tz_changed) {
        cambot_time_set_zone(ops.config->tz);
    }
    if (mask_changed) {
        cambot_privacy_set_enabled(strcmp(ops.config->face_mask, "on") == 0);
    }
    if (turn_on || turn_off) {
        cambot_indexer_set_enabled(turn_on);
    }
    if (watch_on || watch_off) {
        cambot_jev_set_enabled(watch_on);
    }
    cambot_settings_apply_indexing(ops.config);
    printf("settings=saved\n");
    return send_cjson(req, settings_json());
}

/* ---- Model keys (P-2) ---- */

static const char *const KEY_NAMES[] = {"openai", "anthropic", "jev"};

static esp_err_t keys_reply(httpd_req_t *req) {
    cJSON *root = cJSON_CreateObject();
    cJSON *keys = cJSON_AddObjectToObject(root, "keys");
    for (size_t i = 0; keys && i < sizeof KEY_NAMES / sizeof KEY_NAMES[0]; i++) {
        const char *value = cambot_config_get(ops.config, cambot_config_key_field(KEY_NAMES[i]));
        char last4[5];
        cJSON *one = cJSON_AddObjectToObject(keys, KEY_NAMES[i]);
        cJSON_AddBoolToObject(one, "set", value && value[0]);
        if (cambot_config_key_last4(value, last4)) {
            cJSON_AddStringToObject(one, "last4", last4);
        } else {
            cJSON_AddNullToObject(one, "last4");
        }
        memset(last4, 0, sizeof last4);
    }
    return send_cjson(req, root);
}

static esp_err_t keys_get(httpd_req_t *req) {
    if (!ops.authorized(req)) {
        return unauthorized(req);
    }
    return keys_reply(req);
}

/* The config field for /api/v1/keys/<name>, or NULL. */
static const char *key_field_from_uri(httpd_req_t *req, const char **api_name) {
    const char *prefix = "/api/v1/keys/";
    size_t plen = strlen(prefix);
    if (strncmp(req->uri, prefix, plen) != 0) {
        return NULL;
    }
    const char *rest = req->uri + plen;
    size_t len = strcspn(rest, "?");
    for (size_t i = 0; i < sizeof KEY_NAMES / sizeof KEY_NAMES[0]; i++) {
        if (strlen(KEY_NAMES[i]) == len && strncmp(rest, KEY_NAMES[i], len) == 0) {
            *api_name = KEY_NAMES[i];
            return cambot_config_key_field(KEY_NAMES[i]);
        }
    }
    return NULL;
}

/* Store a new value (empty clears) for one key. */
static esp_err_t key_store(httpd_req_t *req, const char *field, const char *api_name, const char *value) {
    static cambot_config_t next;
    next = *ops.config;
    if (cambot_config_set(&next, field, value) != CAMBOT_CONFIG_OK) {
        memset(&next, 0, sizeof next);
        return field_error(req, "400 Bad Request", "invalid", "key");
    }
    esp_err_t err = cambot_config_save(&next);
    if (err != ESP_OK) {
        memset(&next, 0, sizeof next);
        return field_error(req, "500 Internal Server Error", "store", NULL);
    }
    *ops.config = next;
    memset(&next, 0, sizeof next);
    cambot_indexer_set_keys(ops.config->openai_key, ops.config->jev_key);
    printf("keys=%s %s\n", api_name, value[0] ? "set" : "cleared");
    return keys_reply(req);
}

/* PUT /api/v1/keys/<name> {"key":"..."}. */
static esp_err_t key_put(httpd_req_t *req) {
    if (!ops.authorized(req)) {
        return unauthorized(req);
    }
    const char *api_name = NULL;
    const char *field = key_field_from_uri(req, &api_name);
    if (!field) {
        return field_error(req, "404 Not Found", "key", NULL);
    }
    char *raw = read_body(req, 512);
    cJSON *body = raw ? cJSON_Parse(raw) : NULL;
    if (raw) {
        memset(raw, 0, 512);
        free(raw);
    }
    cJSON *key = body ? cJSON_GetObjectItem(body, "key") : NULL;
    esp_err_t err;
    if (!cJSON_IsObject(body) || !cJSON_IsString(key) || !key->valuestring[0] ||
        cJSON_GetArraySize(body) != 1) {
        err = field_error(req, "400 Bad Request", "body", NULL);
    } else {
        err = key_store(req, field, api_name, key->valuestring);
    }
    if (cJSON_IsString(key)) {
        memset(key->valuestring, 0, strlen(key->valuestring));
    }
    cJSON_Delete(body);
    return err;
}

/* DELETE /api/v1/keys/<name>: clear it. Clearing an unset key is fine. */
static esp_err_t key_delete(httpd_req_t *req) {
    if (!ops.authorized(req)) {
        return unauthorized(req);
    }
    const char *api_name = NULL;
    const char *field = key_field_from_uri(req, &api_name);
    if (!field) {
        return field_error(req, "404 Not Found", "key", NULL);
    }
    return key_store(req, field, api_name, "");
}

/* ---- Time zones ---- */

static esp_err_t timezones_get(httpd_req_t *req) {
    if (!ops.authorized(req)) {
        return unauthorized(req);
    }
    cJSON *root = cJSON_CreateObject();
    cJSON *zones = cJSON_AddArrayToObject(root, "zones");
    for (size_t i = 0; zones && cambot_tz_name(i); i++) {
        cJSON_AddItemToArray(zones, cJSON_CreateString(cambot_tz_name(i)));
    }
    return send_cjson(req, root);
}

void cambot_settings_http_register(httpd_handle_t server, const cambot_settings_ops_t *in) {
    ops = *in;
    httpd_uri_t routes[] = {
        {.uri = "/api/v1/settings", .method = HTTP_GET, .handler = settings_get},
        {.uri = "/api/v1/settings", .method = HTTP_POST, .handler = settings_post},
        {.uri = "/api/v1/keys", .method = HTTP_GET, .handler = keys_get},
        {.uri = "/api/v1/keys/*", .method = HTTP_PUT, .handler = key_put},
        {.uri = "/api/v1/keys/*", .method = HTTP_DELETE, .handler = key_delete},
        {.uri = "/api/v1/timezones", .method = HTTP_GET, .handler = timezones_get},
    };
    for (size_t i = 0; i < sizeof routes / sizeof routes[0]; i++) {
        esp_err_t err = httpd_register_uri_handler(server, &routes[i]);
        if (err != ESP_OK) {
            printf("httpd=route_fail uri=%s err=%s\n", routes[i].uri, esp_err_to_name(err));
        }
    }
}
