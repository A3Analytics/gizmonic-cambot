#include "health_http.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

#include "auth_http.h"
#include "cJSON.h"
#include "cambot_health.h"
#include "cambot_privacy.h"
#include "cambot_recorder.h"
#include "cambot_time.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_wifi.h"

#define HTML_CAP 4096

static const char *id;
static const cambot_config_t *cfg;
static bool (*is_authorized)(httpd_req_t *req);

static void copy_alert(cambot_health_alert_t *dst, const cambot_alert_event_t *src) {
    dst->at = src->at;
    snprintf(dst->noul, sizeof dst->noul, "%s", src->noul);
    snprintf(dst->when, sizeof dst->when, "%s", src->when);
    dst->http_status = src->http_status;
    dst->latency_ms = src->latency_ms;
    snprintf(dst->error, sizeof dst->error, "%s", src->error);
}

static void gather(cambot_health_t *h, bool detail) {
    memset(h, 0, sizeof *h);
    snprintf(h->id, sizeof h->id, "%s", id);
    snprintf(h->name, sizeof h->name, "%s", cfg && cfg->name[0] ? cfg->name : id);
    snprintf(h->fw, sizeof h->fw, "%s", esp_app_get_description()->version);
    h->uptime_s = (uint32_t)(esp_timer_get_time() / 1000000);
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        h->have_rssi = true;
        h->rssi = ap.rssi;
    }
    h->time_synced = cambot_time_synced();
    snprintf(h->time_source, sizeof h->time_source, "%s", cambot_time_source_name(cambot_time_source()));
    h->sd_present = cambot_sd_ready();
    h->sd_ok = cambot_sd_space(&h->sd_free_mb, &h->sd_total_mb);
    h->camera_ok = cambot_status_camera_ok();
    /* The last complete minute, from the recorder's RAM counts. */
    time_t now = time(NULL);
    time_t last = now - (now % 60) - 60;
    time_t minute = 0;
    uint16_t frames = 0;
    if (cambot_recorder_minutes(last, last, &minute, &frames, NULL, 1) == 1 && minute == last) {
        h->fps = frames / 60.0;
    }
    h->recording = h->camera_ok && h->sd_ok && frames > 0;
    h->face_mask = cambot_privacy_enabled();
    h->configured = cambot_auth_configured();
    if (!detail) {
        return;
    }
    h->indexing = cambot_indexer_enabled();
    h->watch = cambot_jev_enabled();
    h->hours_kept = cambot_recorder_hours_kept();
    cambot_index_model_use(&h->model_frames_today, &h->model_frames_cap, h->last_model_error,
                           sizeof h->last_model_error, &h->last_model_error_at);
    h->heap_free = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    h->heap_min_free = (uint32_t)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
    h->psram_free = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    h->keep_on = cfg && strcmp(cfg->idx_keep, "on") == 0;
    cambot_alert_log_t log;
    cambot_index_alert_log(&log);
    h->alerts_sent = log.sent;
    h->alerts_failed = log.failed;
    copy_alert(&h->last_alert, &log.last_sent);
    copy_alert(&h->last_alert_failure, &log.last_failure);
}

static esp_err_t send_json(httpd_req_t *req, bool detail) {
    cambot_health_t h;
    char body[1600];
    gather(&h, detail);
    if (cambot_health_json(&h, detail, body, sizeof body) < 0) {
        return httpd_resp_send_500(req);
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, body);
}

static esp_err_t health_get(httpd_req_t *req) {
    return send_json(req, false);
}

static esp_err_t api_health_get(httpd_req_t *req) {
    if (!is_authorized(req)) {
        httpd_resp_set_status(req, "401 Unauthorized");
        return httpd_resp_sendstr(req, "unauthorized\n");
    }
    return send_json(req, true);
}

static esp_err_t root_get(httpd_req_t *req) {
    cambot_health_t h;
    char *page = malloc(HTML_CAP);
    if (!page) {
        return httpd_resp_send_500(req);
    }
    gather(&h, false);
    if (cambot_health_html(&h, page, HTML_CAP) < 0) {
        free(page);
        return httpd_resp_send_500(req);
    }
    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_sendstr(req, page);
    free(page);
    return err;
}

static esp_err_t json_reply(httpd_req_t *req, const char *status, const char *body) {
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, body);
}

/* A JSON integer in [lo, hi]; cJSON keeps numbers as doubles, which hold
 * Unix ms exactly. */
static bool json_int(const cJSON *item, double lo, double hi, int64_t *out) {
    if (!cJSON_IsNumber(item)) {
        return false;
    }
    double v = item->valuedouble;
    if (!(v >= lo && v <= hi) || floor(v) != v) {
        return false;
    }
    *out = (int64_t)v;
    return true;
}

/* POST /api/v1/time {"epoch_s": 1797273005, "ms": 250}: set the clock from
 * the companion (P-4, A-11). Applied when the clock is unset, when it came
 * from HTTP or the companion and is more than 1 s off, or when it came from
 * NTP and is more than 60 s off (cambot_timesync.h). */
static esp_err_t time_post(httpd_req_t *req) {
    if (!is_authorized(req)) {
        httpd_resp_set_status(req, "401 Unauthorized");
        return httpd_resp_sendstr(req, "unauthorized\n");
    }
    char raw[128];
    if (!cambot_auth_read_body(req, raw, sizeof raw)) {
        return json_reply(req, "400 Bad Request", "{\"error\":\"body\"}");
    }
    cJSON *body = cJSON_Parse(raw);
    int64_t epoch_s = 0, ms = 0;
    cJSON *ms_item = body ? cJSON_GetObjectItem(body, "ms") : NULL;
    bool ok = cJSON_IsObject(body) && json_int(cJSON_GetObjectItem(body, "epoch_s"), 0, 1e11, &epoch_s) &&
              (!ms_item || json_int(ms_item, 0, 999, &ms));
    cJSON_Delete(body);
    if (!ok) {
        return json_reply(req, "400 Bad Request", "{\"error\":\"body\"}");
    }
    if (!cambot_time_plausible(epoch_s)) {
        return json_reply(req, "400 Bad Request", "{\"error\":\"time\"}");
    }
    int64_t offset = 0;
    cambot_time_verdict_t verdict = cambot_time_set_from_companion(epoch_s * 1000 + ms, &offset);
    char out[160];
    snprintf(out, sizeof out,
             "{\"result\":\"%s\",\"applied\":%s,\"source\":\"%s\",\"offset_ms\":%lld}",
             cambot_time_verdict_name(verdict), verdict == CAMBOT_TIME_APPLY ? "true" : "false",
             cambot_time_source_name(cambot_time_source()), (long long)offset);
    return json_reply(req, "200 OK", out);
}

void cambot_health_http_register(httpd_handle_t server, const char *camera_id, const cambot_config_t *config,
                                 bool (*authorized)(httpd_req_t *req)) {
    id = camera_id;
    cfg = config;
    is_authorized = authorized;
    httpd_uri_t routes[] = {
        {.uri = "/", .method = HTTP_GET, .handler = root_get},
        {.uri = "/health", .method = HTTP_GET, .handler = health_get},
        {.uri = "/api/v1/health", .method = HTTP_GET, .handler = api_health_get},
        {.uri = "/api/v1/time", .method = HTTP_POST, .handler = time_post},
    };
    for (size_t i = 0; i < sizeof routes / sizeof routes[0]; i++) {
        ESP_ERROR_CHECK(httpd_register_uri_handler(server, &routes[i]));
    }
}
