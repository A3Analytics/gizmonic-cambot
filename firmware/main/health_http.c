#include "health_http.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "auth_http.h"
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

static void gather(cambot_health_t *h, bool detail) {
    memset(h, 0, sizeof *h);
    snprintf(h->id, sizeof h->id, "%s", id);
    snprintf(h->name, sizeof h->name, "%s", id);
    snprintf(h->fw, sizeof h->fw, "%s", esp_app_get_description()->version);
    h->uptime_s = (uint32_t)(esp_timer_get_time() / 1000000);
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        h->have_rssi = true;
        h->rssi = ap.rssi;
    }
    h->time_synced = cambot_time_synced();
    h->sd_present = cambot_sd_ready();
    h->sd_ok = cambot_sd_space(&h->sd_free_mb, &h->sd_total_mb);
    h->camera_ok = cambot_status_camera_ok();
    /* The last complete minute, from the recorder's RAM counts. */
    time_t now = time(NULL);
    time_t last = now - (now % 60) - 60;
    time_t minute = 0;
    uint16_t frames = 0;
    if (cambot_recorder_minutes(last, last, &minute, &frames, 1) == 1 && minute == last) {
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
}

static esp_err_t send_json(httpd_req_t *req, bool detail) {
    cambot_health_t h;
    char body[1024];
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

void cambot_health_http_register(httpd_handle_t server, const char *camera_id, const cambot_config_t *config,
                                 bool (*authorized)(httpd_req_t *req)) {
    id = camera_id;
    cfg = config;
    is_authorized = authorized;
    httpd_uri_t routes[] = {
        {.uri = "/", .method = HTTP_GET, .handler = root_get},
        {.uri = "/health", .method = HTTP_GET, .handler = health_get},
        {.uri = "/api/v1/health", .method = HTTP_GET, .handler = api_health_get},
    };
    for (size_t i = 0; i < sizeof routes / sizeof routes[0]; i++) {
        ESP_ERROR_CHECK(httpd_register_uri_handler(server, &routes[i]));
    }
}
