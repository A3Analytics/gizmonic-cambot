/* Camera firmware entry point. Joins Wi-Fi, sets the clock, records, and
 * serves the API the companion uses. Settings live in NVS
 * (components/config). A build may include an optional secrets.h, which is
 * not committed; its values seed NVS on first boot and whenever they change.
 * Only such a dev-seed build still POSTs to fixr/registrar/serve.py (the FIXR
 * bench setup uses it to find the camera); release builds find each other
 * by mDNS (S-9) and never register.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_camera.h"
#include "esp_chip_info.h"
#include "esp_err.h"
#include "esp_event.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_http_server.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "cambot_config.h"
#include "cambot_config_nvs.h"
#include "cambot_http_work.h"
#include "cambot_improv_serial.h"
#include "cambot_llm_client.h"
#include "cambot_privacy.h"
#include "cambot_recorder.h"
#include "cambot_time.h"
#include "esp_app_desc.h"
#include "health_http.h"
#include "mdns_service.h"
#include "auth_http.h"
#include "settings_http.h"
#include "setup_page.h"

#if __has_include("secrets.h")
#include "secrets.h"
#define CAMBOT_HAVE_SECRETS 1
#endif

#define WIFI_CONNECTED_BIT BIT0
/* FORIOT ESP32-S3-CAM pin map.
 * Y2..Y9 are DVP D0..D7. Same wiring as CAMERA_MODEL_ESP32S3_EYE. */
static const camera_config_t camera_cfg = {
    .pin_pwdn = -1,
    .pin_reset = -1,
    .pin_xclk = 15,
    .pin_sccb_sda = 4,
    .pin_sccb_scl = 5,
    .pin_d7 = 16,
    .pin_d6 = 17,
    .pin_d5 = 18,
    .pin_d4 = 12,
    .pin_d3 = 10,
    .pin_d2 = 8,
    .pin_d1 = 9,
    .pin_d0 = 11,
    .pin_vsync = 6,
    .pin_href = 7,
    .pin_pclk = 13,
    .xclk_freq_hz = 20000000,
    .ledc_timer = LEDC_TIMER_0,
    .ledc_channel = LEDC_CHANNEL_0,
    .pixel_format = PIXFORMAT_JPEG,
    /* TypeSafe needs each side >= 280px (docs.typesafe.ai/images). QVGA is 240 tall. */
    .frame_size = FRAMESIZE_VGA,
    .jpeg_quality = 12,
    .fb_count = 2,
    .fb_location = CAMERA_FB_IN_PSRAM,
    .grab_mode = CAMERA_GRAB_LATEST,
};

static EventGroupHandle_t wifi_events;
static SemaphoreHandle_t camera_lock;
static char camera_id[20];
/* Read by the recorder, indexer and HTTP handlers for the life of the
 * firmware. Written during boot, and afterwards only by the orientation and
 * privacy handlers, which run on the HTTP server task and change only their
 * own fields. */
static cambot_config_t config;

static void make_id(void) {
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(camera_id, sizeof camera_id, "cambot-%02x%02x", mac[4], mac[5]);
}

/* Whether a network is configured. Without one the radio is started (so
 * Improv can scan) but does not try to join anything. */
static volatile bool wifi_have_ssid;
/* Disconnects since the last join attempt began; Improv uses it to give up
 * early on a wrong password instead of waiting out the timeout. */
static volatile int wifi_failures;
static char wifi_ip[16];

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data) {
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (wifi_have_ssid) {
            esp_wifi_connect();
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *event = data;
        xEventGroupClearBits(wifi_events, WIFI_CONNECTED_BIT);
        wifi_failures++;
        printf("wifi=disconnected reason=%d\n", event->reason);
        if (wifi_have_ssid) {
            esp_wifi_connect();
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = data;
        snprintf(wifi_ip, sizeof wifi_ip, IPSTR, IP2STR(&event->ip_info.ip));
        printf("wifi=ip=%s\n", wifi_ip);
        xEventGroupSetBits(wifi_events, WIFI_CONNECTED_BIT);
    }
}

static void start_nvs(void) {
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
}

#ifdef CAMBOT_HAVE_SECRETS
#ifndef CAMBOT_REGISTRAR_URL
#define CAMBOT_REGISTRAR_URL ""
#endif
#ifndef CAMBOT_TZ
#define CAMBOT_TZ "UTC"
#endif
#ifndef CAMBOT_MODEL_KEY
#define CAMBOT_MODEL_KEY ""
#endif
#ifndef CAMBOT_ANTHROPIC_KEY
#define CAMBOT_ANTHROPIC_KEY ""
#endif
#ifndef CAMBOT_JEV_KEY
#define CAMBOT_JEV_KEY ""
#endif
#ifndef CAMBOT_ORIENTATION
#define CAMBOT_ORIENTATION "rotate180"
#endif
#ifndef CAMBOT_FACE_MASK
#define CAMBOT_FACE_MASK "on"
#endif
#ifndef CAMBOT_FACE_MODEL
#define CAMBOT_FACE_MODEL "accurate"
#endif

static void seed_set(cambot_config_t *seed, const char *key, const char *value) {
    cambot_config_err_t err = cambot_config_set(seed, key, value);
    if (err != CAMBOT_CONFIG_OK) {
        printf("config=seed_skip field=%s err=%s\n", key, cambot_config_err_name(err));
    }
}

/* Copy secrets.h into NVS when NVS is empty or secrets.h changed since the
 * last seed. Settings changed on the camera since then are kept until
 * secrets.h changes again. */
static void seed_from_secrets(bool found) {
    static cambot_config_t seed;
    cambot_config_defaults(&seed);
    seed_set(&seed, "wifi_ssid", CAMBOT_WIFI_SSID);
    seed_set(&seed, "wifi_password", CAMBOT_WIFI_PASSWORD);
    seed_set(&seed, "api_token", CAMBOT_CAMERA_PASSWORD);
    seed_set(&seed, "registrar_url", CAMBOT_REGISTRAR_URL);
    seed_set(&seed, "tz", CAMBOT_TZ);
    seed_set(&seed, "orientation", CAMBOT_ORIENTATION);
    seed_set(&seed, "face_mask", CAMBOT_FACE_MASK);
    seed_set(&seed, "face_model", CAMBOT_FACE_MODEL);
    seed_set(&seed, "openai_key", CAMBOT_MODEL_KEY);
    seed_set(&seed, "anthropic_key", CAMBOT_ANTHROPIC_KEY);
    seed_set(&seed, "jev_key", CAMBOT_JEV_KEY);
    uint32_t hash = cambot_config_hash(&seed);
    uint32_t stored = 0;
    if (found && cambot_config_seed_hash(&stored) && stored == hash) {
        return;
    }
    esp_err_t err = cambot_config_save_seeded(&seed, hash);
    if (err == ESP_OK) {
        config = seed;
        printf("config=seeded source=secrets.h\n");
    } else {
        printf("config=seed_fail err=%s\n", esp_err_to_name(err));
    }
}
#endif

static void load_config(void) {
    bool found = false;
    esp_err_t err = cambot_config_load(&config, &found);
    if (err != ESP_OK) {
        printf("config=load_fail err=%s\n", esp_err_to_name(err));
    }
#ifdef CAMBOT_HAVE_SECRETS
    seed_from_secrets(found);
#else
    if (!found) {
        printf("config=empty (no settings saved yet)\n");
    }
#endif
    cambot_config_log(&config);
}

/* Validated lengths: SSID at most 32 bytes, password at most 64. Both
 * fields may be full with no terminator. */
static esp_err_t wifi_apply(const char *ssid, const char *password) {
    wifi_config_t wifi = {0};
    memcpy(wifi.sta.ssid, ssid, strlen(ssid));
    memcpy(wifi.sta.password, password, strlen(password));
    wifi.sta.threshold.authmode = password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    wifi.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    /* Offices often run several access points under one name. The default
     * joins the first one heard, which can be a distant one with a weak
     * signal; scan every channel and join the strongest instead. */
    wifi.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    wifi.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    wifi.sta.pmf_cfg.capable = true;
    wifi.sta.pmf_cfg.required = false;
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &wifi);
    memset(&wifi, 0, sizeof wifi);
    return err;
}

static void start_wifi(void) {
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &on_wifi, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &on_wifi, NULL));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    /* Before the first DHCP request, so it asks for an NTP server. */
    cambot_time_start(config.tz);
    wifi_have_ssid = cambot_config_wifi_ready(&config);
    if (wifi_have_ssid) {
        ESP_ERROR_CHECK(wifi_apply(config.wifi_ssid, config.wifi_password));
        printf("wifi=connecting ssid=%s\n", config.wifi_ssid);
    } else {
        /* The radio still starts so Improv can scan and join (S-1, S-3). */
        printf("wifi=unset (no SSID saved; waiting for setup)\n");
    }
    ESP_ERROR_CHECK(esp_wifi_start());
}

/* ---- Improv: Wi-Fi setup over the USB serial port (S-3, S-4) ---- */

#define IMPROV_JOIN_TIMEOUT_MS 30000
#define IMPROV_MAX_FAILURES 4

static improv_state_t improv_state(void) {
    return (xEventGroupGetBits(wifi_events) & WIFI_CONNECTED_BIT) ? IMPROV_STATE_PROVISIONED : IMPROV_STATE_READY;
}

static void wifi_join(const char *ssid, const char *password) {
    /* Stop the event handler from rejoining the old network first: the
     * driver refuses new settings while it is in the middle of a join. */
    wifi_have_ssid = false;
    esp_wifi_disconnect();
    vTaskDelay(pdMS_TO_TICKS(300)); /* let the old link's disconnect event pass */
    xEventGroupClearBits(wifi_events, WIFI_CONNECTED_BIT);
    wifi_failures = 0;
    if (!ssid[0]) {
        return;
    }
    esp_err_t err = ESP_FAIL;
    for (int i = 0; i < 10 && err != ESP_OK; i++) {
        err = wifi_apply(ssid, password);
        if (err != ESP_OK) {
            esp_wifi_disconnect();
            vTaskDelay(pdMS_TO_TICKS(200));
        }
    }
    if (err != ESP_OK) {
        printf("wifi=config_fail err=%s\n", esp_err_to_name(err));
        wifi_failures = IMPROV_MAX_FAILURES; /* report a failed join */
        return;
    }
    wifi_failures = 0;
    wifi_have_ssid = true;
    esp_wifi_connect();
}

/* Try the new network. The saved settings change only if it joins, so a
 * typo never strands a camera that was already online. */
static bool improv_connect(const char *ssid, const char *password, char *url, size_t cap) {
    cambot_config_t trial = config;
    if (cambot_config_set(&trial, "wifi_ssid", ssid) != CAMBOT_CONFIG_OK ||
        cambot_config_set(&trial, "wifi_password", password) != CAMBOT_CONFIG_OK) {
        printf("improv=rejected (SSID or password not valid)\n");
        memset(&trial, 0, sizeof trial);
        return false;
    }
    printf("improv=trying ssid=%s\n", ssid);
    wifi_join(ssid, password);
    int64_t end = esp_timer_get_time() + (int64_t)IMPROV_JOIN_TIMEOUT_MS * 1000;
    bool joined = false;
    while (esp_timer_get_time() < end && wifi_failures < IMPROV_MAX_FAILURES) {
        if (xEventGroupWaitBits(wifi_events, WIFI_CONNECTED_BIT, pdFALSE, pdTRUE, pdMS_TO_TICKS(200)) &
            WIFI_CONNECTED_BIT) {
            joined = true;
            break;
        }
    }
    if (!joined) {
        printf("improv=join_failed ssid=%s\n", ssid);
        memset(&trial, 0, sizeof trial);
        wifi_join(config.wifi_ssid, config.wifi_password); /* back to what worked, if anything */
        return false;
    }
    memcpy(config.wifi_ssid, trial.wifi_ssid, sizeof config.wifi_ssid);
    memcpy(config.wifi_password, trial.wifi_password, sizeof config.wifi_password);
    memset(&trial, 0, sizeof trial);
    esp_err_t err = cambot_config_save(&config);
    printf("improv=joined ssid=%s saved=%s\n", ssid, err == ESP_OK ? "yes" : esp_err_to_name(err));
    return cambot_setup_new_url(wifi_ip, url, cap);
}

static bool improv_url(char *url, size_t cap) {
    return wifi_ip[0] && cambot_setup_new_url(wifi_ip, url, cap);
}

static void improv_info(const char *out[4]) {
    out[0] = "Cambot";
    out[1] = esp_app_get_description()->version;
    out[2] = "ESP32-S3";
    out[3] = camera_id;
}

static void improv_scan(void (*emit)(const char *ssid, int rssi, bool secured)) {
    wifi_scan_config_t scan = {.show_hidden = false};
    esp_err_t err = esp_wifi_scan_start(&scan, true);
    if (err != ESP_OK) {
        /* A join in progress blocks scanning; give it a moment once. */
        vTaskDelay(pdMS_TO_TICKS(1500));
        err = esp_wifi_scan_start(&scan, true);
    }
    if (err != ESP_OK) {
        printf("improv=scan_fail err=%s\n", esp_err_to_name(err));
        return;
    }
    uint16_t n = 20;
    wifi_ap_record_t *aps = calloc(n, sizeof *aps);
    if (!aps) {
        esp_wifi_clear_ap_list();
        return;
    }
    esp_wifi_scan_get_ap_records(&n, aps); /* strongest first */
    for (uint16_t i = 0; i < n; i++) {
        const char *ssid = (const char *)aps[i].ssid;
        bool seen = ssid[0] == '\0';
        for (uint16_t j = 0; j < i && !seen; j++) {
            seen = strcmp(ssid, (const char *)aps[j].ssid) == 0; /* one row per name */
        }
        if (!seen) {
            emit(ssid, aps[i].rssi, aps[i].authmode != WIFI_AUTH_OPEN);
        }
    }
    free(aps);
}

static const cambot_improv_ops_t improv_ops = {
    .state = improv_state,
    .connect = improv_connect,
    .url = improv_url,
    .info = improv_info,
    .scan = improv_scan,
};

#ifdef CAMBOT_HAVE_SECRETS
/* Dev-seed builds only: tell fixr/registrar/serve.py where the camera is.
 * The release build has no registrar (S-9). */
static void register_once(void) {
    char body[128];
    snprintf(body, sizeof body, "{\"id\":\"%s\",\"fw\":\"setup\",\"board\":\"foriot_s3cam\"}", camera_id);

    esp_http_client_config_t cfg = {
        .url = config.registrar_url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 4000,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) {
        printf("register=fail err=init\n");
        return;
    }
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_post_field(client, body, (int)strlen(body));
    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);
    if (err == ESP_OK && status == 200) {
        printf("register=ok id=%s\n", camera_id);
    } else {
        printf("register=fail err=%d status=%d\n", (int)err, status);
    }
}

static void register_task(void *arg) {
    (void)arg;
    if (!config.registrar_url[0]) {
        printf("register=off (no registrar URL)\n");
        vTaskDelete(NULL);
        return;
    }
    while (1) {
        xEventGroupWaitBits(wifi_events, WIFI_CONNECTED_BIT, pdFALSE, pdTRUE, portMAX_DELAY);
        register_once();
        vTaskDelay(pdMS_TO_TICKS(15000));
    }
}
#endif

static bool authorized(httpd_req_t *req) {
    return cambot_auth_authorized(req);
}

static esp_err_t ping_get(httpd_req_t *req) {
    char body[160];
    snprintf(body, sizeof body, "{\"ok\":true,\"id\":\"%s\",\"fw\":\"%s\",\"configured\":%s}", camera_id,
             esp_app_get_description()->version, cambot_auth_configured() ? "true" : "false");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, body);
}

static esp_err_t frame_get(httpd_req_t *req) {
    if (!authorized(req)) {
        httpd_resp_set_status(req, "401 Unauthorized");
        return httpd_resp_sendstr(req, "unauthorized\n");
    }
    /* A recorded frame, a clip, a noul test or an MCP call is in progress:
     * give way to it rather than compete for the face search, the card and
     * Wi-Fi. The reply says why; viewers poll again and resume on their own. */
    if (cambot_work_preempt_live(req)) {
        return ESP_OK;
    }

    /* Prefer the recorder's last JPEG so preview does not steal the sensor.
     * One masked copy per recorder frame is shared by every viewer (P-5). */
    size_t cached_len = 0;
    uint32_t seq = 0;
    uint8_t *cached = heap_caps_malloc(120 * 1024, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (cached && cambot_recorder_peek_jpeg_seq(cached, 120 * 1024, &cached_len, &seq) && cached_len > 0) {
        esp_err_t err = cambot_privacy_httpd_send_live(req, cached, cached_len, seq);
        free(cached);
        return err;
    }
    free(cached);

    xSemaphoreTake(camera_lock, portMAX_DELAY);
    camera_fb_t *frame = NULL;
    for (int i = 0; i < 5; i++) {
        camera_fb_t *got = esp_camera_fb_get();
        if (!got) {
            continue;
        }
        int jpeg = got->len > 1 && got->buf[0] == 0xff && got->buf[1] == 0xd8;
        if (jpeg) {
            if (frame) {
                esp_camera_fb_return(frame);
            }
            frame = got;
            break;
        }
        esp_camera_fb_return(got);
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    if (!frame) {
        xSemaphoreGive(camera_lock);
        httpd_resp_set_status(req, "503 Service Unavailable");
        return httpd_resp_sendstr(req, "camera=fail err=no_frame\n");
    }
    /* Copy out and release the sensor before masking and sending. */
    uint8_t *copy = heap_caps_malloc(frame->len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    size_t copy_len = frame->len;
    if (copy) {
        memcpy(copy, frame->buf, frame->len);
    }
    esp_camera_fb_return(frame);
    xSemaphoreGive(camera_lock);
    if (!copy) {
        httpd_resp_send_500(req);
        return ESP_OK;
    }
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Cambot-Preview", "live");
    esp_err_t err = cambot_privacy_httpd_send_jpeg(req, copy, copy_len);
    free(copy);
    return err;
}

/* Apply an orientation name to the sensor. The sensor flips and mirrors as it
 * reads out, so this costs nothing per frame and every consumer (recorder,
 * masking, preview) sees the corrected image. A quarter turn is made as each
 * frame leaves the camera (cambot_privacy_set_turn). */
static bool apply_orientation(const char *name) {
    bool vflip = false, hmirror = false;
    if (!cambot_orientation_parse(name, &vflip, &hmirror)) {
        return false;
    }
    xSemaphoreTake(camera_lock, portMAX_DELAY);
    sensor_t *sensor = esp_camera_sensor_get();
    bool ok = sensor && sensor->set_vflip && sensor->set_hmirror && sensor->set_vflip(sensor, vflip) == 0 &&
              sensor->set_hmirror(sensor, hmirror) == 0;
    xSemaphoreGive(camera_lock);
    if (ok) {
        cambot_privacy_set_turn(cambot_orientation_turn(name));
    }
    printf("orientation=%s %s\n", name, ok ? "applied" : "fail");
    return ok;
}

static esp_err_t orientation_reply(httpd_req_t *req) {
    char body[64];
    snprintf(body, sizeof body, "{\"orientation\":\"%s\"}", config.orientation);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, body);
}

static esp_err_t orientation_get(httpd_req_t *req) {
    if (!authorized(req)) {
        httpd_resp_set_status(req, "401 Unauthorized");
        return httpd_resp_sendstr(req, "unauthorized\n");
    }
    return orientation_reply(req);
}

/* POST {"orientation":"rotate180"}: applies at once and is kept across
 * reboots, until secrets.h changes and seeds the camera again. */
static esp_err_t orientation_post(httpd_req_t *req) {
    if (!authorized(req)) {
        httpd_resp_set_status(req, "401 Unauthorized");
        return httpd_resp_sendstr(req, "unauthorized\n");
    }
    char raw[128];
    if (req->content_len <= 0 || req->content_len >= sizeof raw) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "body must be a small JSON object");
        return ESP_OK;
    }
    int got = 0;
    while (got < req->content_len) {
        int n = httpd_req_recv(req, raw + got, (size_t)(req->content_len - got));
        if (n <= 0) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "could not read body");
            return ESP_OK;
        }
        got += n;
    }
    raw[got] = '\0';
    cJSON *body = cJSON_Parse(raw);
    cJSON *name = body ? cJSON_GetObjectItem(body, "orientation") : NULL;
    const char *value = cJSON_IsString(name) ? name->valuestring : NULL;
    if (!value || cambot_config_check("orientation", value) != CAMBOT_CONFIG_OK) {
        cJSON_Delete(body);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "orientation must be normal, flip, mirror, rotate90, rotate180 or rotate270");
        return ESP_OK;
    }
    cambot_config_t next = config;
    cambot_config_set(&next, "orientation", value);
    cJSON_Delete(body);
    if (!apply_orientation(next.orientation)) {
        httpd_resp_set_status(req, "503 Service Unavailable");
        return httpd_resp_sendstr(req, "camera=fail err=no_sensor\n");
    }
    esp_err_t err = cambot_config_save(&next);
    if (err != ESP_OK) {
        apply_orientation(config.orientation);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "could not store orientation");
        return ESP_OK;
    }
    memcpy(config.orientation, next.orientation, sizeof config.orientation);
    return orientation_reply(req);
}

/* Face masking settings. GET: {"face_mask":"on","face_model":"accurate",
 * "model_active":"...","restart_needed":false,"privacy":{status}}.
 * POST {"face_mask":"off"} applies at once; POST {"face_model":"fast"} is
 * saved and loads at the next restart (a model loaded while the camera is
 * busy can briefly use up internal RAM). Both are kept across reboots, until
 * secrets.h changes and seeds the camera again. */
static char face_model_active[10];

static esp_err_t privacy_reply(httpd_req_t *req) {
    char status[640], live[160], body[1100];
    if (cambot_privacy_status_json(status, sizeof status) < 0 || cambot_privacy_live_json(live, sizeof live) < 0) {
        httpd_resp_send_500(req);
        return ESP_OK;
    }
    snprintf(body, sizeof body,
             "{\"face_mask\":\"%s\",\"face_model\":\"%s\",\"model_active\":\"%s\",\"restart_needed\":%s,"
             "\"privacy\":%s,\"live\":%s}",
             config.face_mask, config.face_model, face_model_active,
             strcmp(config.face_model, face_model_active) != 0 ? "true" : "false", status, live);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, body);
}

static esp_err_t privacy_get(httpd_req_t *req) {
    if (!authorized(req)) {
        httpd_resp_set_status(req, "401 Unauthorized");
        return httpd_resp_sendstr(req, "unauthorized\n");
    }
    return privacy_reply(req);
}

static esp_err_t privacy_post(httpd_req_t *req) {
    if (!authorized(req)) {
        httpd_resp_set_status(req, "401 Unauthorized");
        return httpd_resp_sendstr(req, "unauthorized\n");
    }
    char raw[160];
    if (req->content_len <= 0 || req->content_len >= sizeof raw) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "body must be a small JSON object");
        return ESP_OK;
    }
    int got = 0;
    while (got < req->content_len) {
        int n = httpd_req_recv(req, raw + got, (size_t)(req->content_len - got));
        if (n <= 0) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "could not read body");
            return ESP_OK;
        }
        got += n;
    }
    raw[got] = '\0';
    cJSON *body = cJSON_Parse(raw);
    cJSON *mask = body ? cJSON_GetObjectItem(body, "face_mask") : NULL;
    cJSON *model = body ? cJSON_GetObjectItem(body, "face_model") : NULL;
    cambot_config_t next = config;
    bool ok = body && (mask || model);
    if (ok && mask) {
        ok = cJSON_IsString(mask) && cambot_config_set(&next, "face_mask", mask->valuestring) == CAMBOT_CONFIG_OK;
    }
    if (ok && model) {
        ok = cJSON_IsString(model) && cambot_config_set(&next, "face_model", model->valuestring) == CAMBOT_CONFIG_OK;
    }
    cJSON_Delete(body);
    if (!ok) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                            "send face_mask (on or off) and/or face_model (fast or accurate)");
        return ESP_OK;
    }
    if (cambot_config_save(&next) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "could not store the setting");
        return ESP_OK;
    }
    memcpy(config.face_mask, next.face_mask, sizeof config.face_mask);
    memcpy(config.face_model, next.face_model, sizeof config.face_model);
    cambot_privacy_set_enabled(strcmp(config.face_mask, "on") == 0);
    return privacy_reply(req);
}

static void start_http(void) {
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = 80;
    cfg.stack_size = 12288;
    cfg.max_uri_handlers = 56;
    cfg.uri_match_fn = httpd_uri_match_wildcard;
    cfg.lru_purge_enable = true;
    httpd_handle_t server = NULL;
    ESP_ERROR_CHECK(httpd_start(&server, &cfg));
    httpd_uri_t ping = {.uri = "/api/v1/ping", .method = HTTP_GET, .handler = ping_get};
    httpd_uri_t frame = {.uri = "/api/v1/frame.jpg", .method = HTTP_GET, .handler = frame_get};
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &ping));
    cambot_setup_register(server);
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &frame));
    httpd_uri_t orient_get = {.uri = "/api/v1/orientation", .method = HTTP_GET, .handler = orientation_get};
    httpd_uri_t orient_post = {.uri = "/api/v1/orientation", .method = HTTP_POST, .handler = orientation_post};
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &orient_get));
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &orient_post));
    httpd_uri_t priv_get = {.uri = "/api/v1/privacy", .method = HTTP_GET, .handler = privacy_get};
    httpd_uri_t priv_post = {.uri = "/api/v1/privacy", .method = HTTP_POST, .handler = privacy_post};
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &priv_get));
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &priv_post));
    cambot_health_http_register(server, camera_id, &config, authorized);
    const cambot_settings_ops_t settings_ops = {
        .config = &config,
        .camera_id = camera_id,
        .face_model_active = face_model_active,
        .authorized = authorized,
        .apply_orientation = apply_orientation,
    };
    cambot_settings_http_register(server, &settings_ops);
    cambot_http_register(server, cambot_auth_authorized);
    cambot_auth_register(server);
    printf("httpd=ok port=80\n");
}

static void log_camera(void) {
    camera_fb_t *frame = NULL;
    for (int i = 0; i < 8; i++) {
        if (frame) {
            esp_camera_fb_return(frame);
        }
        frame = esp_camera_fb_get();
        if (!frame) {
            printf("camera=fail err=no_frame\n");
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    sensor_t *sensor = esp_camera_sensor_get();
    unsigned pid = sensor ? sensor->id.PID : 0;
    printf("camera=ok pid=0x%04x bytes=%u width=%u height=%u\n", pid, (unsigned)frame->len,
           (unsigned)frame->width, (unsigned)frame->height);
    esp_camera_fb_return(frame);
}

void app_main(void) {
    esp_chip_info_t chip;
    uint32_t flash_bytes = 0;
    size_t psram_bytes = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);

    esp_chip_info(&chip);
    esp_flash_get_size(NULL, &flash_bytes);
    make_id();
    printf("boot=HELLO cambot fw=setup board=foriot_s3cam id=%s\n", camera_id);
    printf("chip=esp32s3 cores=%d rev=%d flash_mb=%u psram_mb=%u\n", chip.cores, chip.revision,
           (unsigned)(flash_bytes / (1024 * 1024)), (unsigned)(psram_bytes / (1024 * 1024)));

    start_nvs();
    load_config();
    cambot_auth_start(&config);
    /* Before anything can send a frame. The model loads once, when masking
     * starts; face_model changes apply at the next restart. */
    snprintf(face_model_active, sizeof face_model_active, "%s", config.face_model);
    cambot_privacy_configure(config.face_model, strcmp(config.face_mask, "on") == 0);
    cambot_privacy_set_turn(cambot_orientation_turn(config.orientation)); /* recordings need it without a sensor too */

    /* A sensor that fails to start (loose ribbon, damaged module) must not take
     * the network down with it: the camera still joins Wi-Fi, serves its API
     * and reports "camera":"fail" in status, so it can be diagnosed and
     * updated without a USB cable. Frame requests answer 503. */
    camera_lock = xSemaphoreCreateMutex();
    esp_err_t err = esp_camera_init(&camera_cfg);
    bool camera_ok = err == ESP_OK;
    if (camera_ok) {
        apply_orientation(config.orientation);
        log_camera();
    } else {
        printf("camera=fail err=%d (continuing without the sensor)\n", (int)err);
    }
    cambot_status_set_camera_ok(camera_ok);

    /* Load the face model before Wi-Fi and the recorder start. The load
     * briefly needs most of the internal RAM that SD DMA and Wi-Fi use; done
     * later, it cost the recorder writes and could abort the firmware. */
    cambot_privacy_start();
    cambot_privacy_wait_ready(10000);

    wifi_events = xEventGroupCreate();
    cambot_setup_init(&config, camera_id);
    start_wifi();
    cambot_mdns_start(camera_id, esp_app_get_description()->version, cambot_auth_configured());
    start_http();
    cambot_improv_serial_start(&improv_ops);
    cambot_settings_apply_indexing(&config);
    if (camera_ok) {
        cambot_recorder_start(camera_lock);
    } else {
        printf("recording=off (no camera)\n");
    }
    cambot_llm_drivers_ready();
    /* The web server and masking started, so this image is good. After an
     * update over Wi-Fi the bootloader returns to the previous image if a new
     * one reboots before reaching this point. A sensor fault does not block
     * this: the previous image would not fix the hardware, and a reachable
     * image can still be updated. */
    esp_err_t valid = esp_ota_mark_app_valid_cancel_rollback();
    printf("ota slot=%s valid=%s\n", esp_ota_get_running_partition()->label,
           valid == ESP_OK ? "yes" : esp_err_to_name(valid));
    printf("llm openai=%s anthropic=%s jev=%s\n", config.openai_key[0] ? "set" : "missing",
           config.anthropic_key[0] ? "set" : "missing", config.jev_key[0] ? "set" : "missing");
#ifdef CAMBOT_HAVE_SECRETS
    xTaskCreate(register_task, "register", 8192, NULL, 5, NULL);
#endif
}
