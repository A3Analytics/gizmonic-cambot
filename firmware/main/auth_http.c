#include "auth_http.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "cJSON.h"
#include "cambot_config_nvs.h"
#include "cambot_time.h"
#include "driver/gpio.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "mbedtls/md.h"
#include "mbedtls/pkcs5.h"
#include "mbedtls/sha256.h"
#include "mdns_service.h"
#include "nvs.h"

#define NS "auth"
#define KEY "state"
#define BOOT_GPIO GPIO_NUM_0
#define BOOT_WINDOW_US (2LL * 60 * 1000000)
#define HEADER_CAP 128

static cambot_auth_state_t state;
static cambot_auth_limiter_t limiter;
static SemaphoreHandle_t lock;
static int64_t boot_pressed_at; /* esp_timer time; 0 for never */
/* SHA-256 of an admin password last accepted as a Bearer value, so a client
 * from before tokens does not pay for PBKDF2 on every request. RAM only. */
static uint8_t legacy_ok[CAMBOT_AUTH_HASH_LEN];
static bool legacy_ok_set;

static void sha256(const uint8_t *data, size_t len, uint8_t out[CAMBOT_AUTH_HASH_LEN]) {
    mbedtls_sha256(data, len, out, 0);
}

static bool pbkdf2(const char *password, const uint8_t *salt, size_t salt_len, uint32_t iterations,
                   uint8_t out[CAMBOT_AUTH_HASH_LEN]) {
    return mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256, (const unsigned char *)password, strlen(password), salt,
                                         salt_len, iterations, CAMBOT_AUTH_HASH_LEN, out) == 0;
}

static void fill_random(uint8_t *out, size_t len) {
    esp_fill_random(out, len);
}

static const cambot_auth_crypto_t CRYPTO = {sha256, pbkdf2, fill_random};

static int64_t now_ms(void) {
    return esp_timer_get_time() / 1000;
}

static esp_err_t save_state(void) {
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_blob(nvs, KEY, &state, sizeof state);
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    nvs_close(nvs);
    return err;
}

static void load_state(void) {
    cambot_auth_init(&state);
    nvs_handle_t nvs;
    if (nvs_open(NS, NVS_READONLY, &nvs) != ESP_OK) {
        return;
    }
    static cambot_auth_state_t got;
    size_t len = sizeof got;
    esp_err_t err = nvs_get_blob(nvs, KEY, &got, &len);
    nvs_close(nvs);
    if (err == ESP_OK && len == sizeof got && cambot_auth_valid(&got)) {
        state = got;
    } else if (err != ESP_ERR_NVS_NOT_FOUND) {
        printf("auth=reset err=%s len=%u\n", esp_err_to_name(err), (unsigned)len);
    }
    memset(&got, 0, sizeof got);
}

static void boot_poll(void *arg) {
    static int last = 1;
    int level = gpio_get_level(BOOT_GPIO);
    if (last == 1 && level == 0) {
        boot_pressed_at = esp_timer_get_time();
        printf("auth=boot_pressed (setup allowed for 2 minutes)\n");
    }
    last = level;
}

static void start_boot_button(void) {
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << BOOT_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    if (gpio_config(&io) != ESP_OK) {
        printf("auth=boot_button_off\n");
        return;
    }
    const esp_timer_create_args_t args = {.callback = boot_poll, .name = "boot_btn"};
    esp_timer_handle_t timer;
    if (esp_timer_create(&args, &timer) == ESP_OK) {
        esp_timer_start_periodic(timer, 50 * 1000);
    }
}

void cambot_auth_start(cambot_config_t *cfg) {
    lock = xSemaphoreCreateMutex();
    load_state();
    if (cfg->api_token[0]) {
        /* A plain password from older firmware or secrets.h: hash it, then
         * drop the plain copy. Tokens already made are kept. */
        cambot_auth_err_t err = cambot_auth_hash_password(&state, &CRYPTO, cfg->api_token);
        if (err == CAMBOT_AUTH_OK && save_state() == ESP_OK) {
            memset(cfg->api_token, 0, sizeof cfg->api_token);
            esp_err_t saved = cambot_config_save(cfg);
            printf("auth=migrated config_cleared=%s\n", saved == ESP_OK ? "yes" : esp_err_to_name(saved));
        } else {
            printf("auth=migrate_fail err=%s\n", cambot_auth_err_name(err));
            load_state();
        }
    }
    printf("auth password=%s tokens=%d\n", state.have_password ? "set" : "unset", cambot_auth_token_count(&state));
    start_boot_button();
}

bool cambot_auth_configured(void) {
    return state.have_password != 0;
}

bool cambot_auth_boot_recent(void) {
    int64_t at = boot_pressed_at;
    return at && esp_timer_get_time() - at < BOOT_WINDOW_US;
}

void cambot_auth_boot_consume(void) {
    boot_pressed_at = 0;
}

int64_t cambot_auth_limit_wait(void) {
    xSemaphoreTake(lock, portMAX_DELAY);
    int64_t wait = cambot_auth_limiter_wait(&limiter, now_ms());
    xSemaphoreGive(lock);
    return wait;
}

void cambot_auth_limit_fail(void) {
    xSemaphoreTake(lock, portMAX_DELAY);
    cambot_auth_limiter_fail(&limiter, now_ms());
    uint32_t failures = limiter.failures;
    xSemaphoreGive(lock);
    printf("auth=login_failed count=%u\n", (unsigned)failures);
}

static uint32_t created_now(void) {
    return cambot_time_synced() ? (uint32_t)time(NULL) : 0;
}

/* The token id for this request: >0 a token, UINT32_MAX the admin password, 0 neither. */
static uint32_t request_identity(httpd_req_t *req) {
    char header[HEADER_CAP];
    size_t len = httpd_req_get_hdr_value_len(req, "Authorization");
    if (len == 0 || len >= sizeof header ||
        httpd_req_get_hdr_value_str(req, "Authorization", header, sizeof header) != ESP_OK) {
        return 0;
    }
    const char *value = cambot_auth_bearer(header);
    uint32_t id = 0;
    if (!value) {
        id = 0;
    } else if (cambot_auth_is_token(value)) {
        xSemaphoreTake(lock, portMAX_DELAY);
        id = cambot_auth_find_token(&state, &CRYPTO, value);
        xSemaphoreGive(lock);
    } else if (state.have_password) {
        /* Compatibility: the admin password as the Bearer value. */
        uint8_t digest[CAMBOT_AUTH_HASH_LEN];
        sha256((const uint8_t *)value, strlen(value), digest);
        xSemaphoreTake(lock, portMAX_DELAY);
        unsigned diff = 0;
        for (int i = 0; i < CAMBOT_AUTH_HASH_LEN; i++) {
            diff |= digest[i] ^ legacy_ok[i];
        }
        bool cached = legacy_ok_set && diff == 0;
        if (!cached && cambot_auth_limiter_wait(&limiter, now_ms()) == 0) {
            if (cambot_auth_verify_password(&state, &CRYPTO, value)) {
                memcpy(legacy_ok, digest, sizeof legacy_ok);
                legacy_ok_set = cached = true;
                cambot_auth_limiter_ok(&limiter);
                printf("auth=password_as_bearer (client from before tokens)\n");
            } else {
                cambot_auth_limiter_fail(&limiter, now_ms());
            }
        }
        xSemaphoreGive(lock);
        memset(digest, 0, sizeof digest);
        id = cached ? UINT32_MAX : 0;
    }
    memset(header, 0, sizeof header);
    return id;
}

bool cambot_auth_authorized(httpd_req_t *req) {
    return request_identity(req) != 0;
}

cambot_auth_err_t cambot_auth_setup(const char *password, const char *token_name, char *token, uint32_t *id,
                                    uint32_t *created) {
    cambot_auth_err_t err = cambot_auth_check_password(password);
    if (err == CAMBOT_AUTH_OK && token_name) {
        err = cambot_auth_check_name(token_name);
    }
    if (err != CAMBOT_AUTH_OK) {
        return err;
    }
    static cambot_auth_state_t next;
    xSemaphoreTake(lock, portMAX_DELAY);
    next = state;
    err = cambot_auth_set_password(&next, &CRYPTO, password);
    if (err == CAMBOT_AUTH_OK) {
        cambot_auth_revoke_all(&next);
        if (token_name) {
            *created = created_now();
            err = cambot_auth_create_token(&next, &CRYPTO, token_name, *created, token, id);
        }
    }
    if (err == CAMBOT_AUTH_OK) {
        cambot_auth_state_t old = state;
        state = next;
        if (save_state() != ESP_OK) {
            state = old;
            err = CAMBOT_AUTH_FAILED;
        } else {
            legacy_ok_set = false;
            cambot_auth_limiter_ok(&limiter);
        }
        memset(&old, 0, sizeof old);
    }
    memset(&next, 0, sizeof next);
    xSemaphoreGive(lock);
    if (err == CAMBOT_AUTH_OK) {
        cambot_mdns_set_configured(true);
        printf("auth=password_set tokens=%d\n", token_name ? 1 : 0);
    }
    return err;
}

static esp_err_t reply(httpd_req_t *req, const char *status, const char *body) {
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, body);
}

esp_err_t cambot_auth_send_limited(httpd_req_t *req, int64_t wait_ms) {
    static char retry[12];
    char body[64];
    long seconds = (long)((wait_ms + 999) / 1000);
    snprintf(retry, sizeof retry, "%ld", seconds);
    snprintf(body, sizeof body, "{\"error\":\"rate_limited\",\"retry_after\":%ld}", seconds);
    httpd_resp_set_hdr(req, "Retry-After", retry);
    return reply(req, "429 Too Many Requests", body);
}

bool cambot_auth_read_body(httpd_req_t *req, char *buf, size_t cap) {
    if (req->content_len <= 0 || req->content_len >= cap) {
        return false;
    }
    int got = 0;
    while (got < (int)req->content_len) {
        int r = httpd_req_recv(req, buf + got, req->content_len - got);
        if (r <= 0) {
            memset(buf, 0, cap);
            return false;
        }
        got += r;
    }
    buf[got] = '\0';
    return true;
}

static esp_err_t unauthorized(httpd_req_t *req) {
    httpd_resp_set_status(req, "401 Unauthorized");
    return httpd_resp_sendstr(req, "unauthorized\n");
}

/* POST /api/v1/tokens {"password", "name"}: log in and make a named token. */
static esp_err_t tokens_post(httpd_req_t *req) {
    char body[256];
    if (!cambot_auth_read_body(req, body, sizeof body)) {
        return reply(req, "400 Bad Request", "{\"error\":\"body\"}");
    }
    cJSON *json = cJSON_Parse(body);
    memset(body, 0, sizeof body);
    const cJSON *p = cJSON_GetObjectItem(json, "password");
    const cJSON *n = cJSON_GetObjectItem(json, "name");
    esp_err_t sent;
    if (!cJSON_IsString(p) || !cJSON_IsString(n)) {
        sent = reply(req, "400 Bad Request", "{\"error\":\"body\"}");
    } else if (cambot_auth_check_name(n->valuestring) != CAMBOT_AUTH_OK) {
        sent = reply(req, "400 Bad Request", "{\"error\":\"name\"}");
    } else if (!state.have_password) {
        sent = reply(req, "409 Conflict", "{\"error\":\"not_configured\"}");
    } else {
        int64_t wait = cambot_auth_limit_wait();
        if (wait > 0) {
            sent = cambot_auth_send_limited(req, wait);
        } else {
            char token[CAMBOT_AUTH_TOKEN_CAP];
            uint32_t id = 0, created = created_now();
            static cambot_auth_state_t next;
            xSemaphoreTake(lock, portMAX_DELAY);
            bool ok = cambot_auth_verify_password(&state, &CRYPTO, p->valuestring);
            cambot_auth_err_t err = CAMBOT_AUTH_OK;
            if (ok) {
                cambot_auth_limiter_ok(&limiter);
                next = state;
                err = cambot_auth_create_token(&next, &CRYPTO, n->valuestring, created, token, &id);
                if (err == CAMBOT_AUTH_OK) {
                    cambot_auth_state_t old = state;
                    state = next;
                    if (save_state() != ESP_OK) {
                        state = old;
                        err = CAMBOT_AUTH_FAILED;
                    }
                    memset(&old, 0, sizeof old);
                }
                memset(&next, 0, sizeof next);
            }
            xSemaphoreGive(lock);
            if (!ok) {
                cambot_auth_limit_fail();
                sent = reply(req, "401 Unauthorized", "{\"error\":\"password\"}");
            } else if (err == CAMBOT_AUTH_FULL) {
                sent = reply(req, "409 Conflict", "{\"error\":\"full\"}");
            } else if (err != CAMBOT_AUTH_OK) {
                sent = reply(req, "500 Internal Server Error", "{\"error\":\"store\"}");
            } else {
                char out[192];
                char when[16];
                snprintf(when, sizeof when, created ? "%u" : "null", (unsigned)created);
                snprintf(out, sizeof out, "{\"id\":%u,\"name\":\"%s\",\"created\":%s,\"token\":\"%s\"}",
                         (unsigned)id, n->valuestring, when, token);
                printf("auth=token_created id=%u tokens=%d\n", (unsigned)id, cambot_auth_token_count(&state));
                sent = reply(req, "201 Created", out);
                memset(out, 0, sizeof out);
            }
            memset(token, 0, sizeof token);
        }
    }
    cJSON *pw = cJSON_GetObjectItem(json, "password");
    if (cJSON_IsString(pw)) {
        memset(pw->valuestring, 0, strlen(pw->valuestring));
    }
    cJSON_Delete(json);
    return sent;
}

static esp_err_t tokens_get(httpd_req_t *req) {
    uint32_t me = request_identity(req);
    if (!me) {
        return unauthorized(req);
    }
    char out[CAMBOT_AUTH_MAX_TOKENS * 96 + 32];
    xSemaphoreTake(lock, portMAX_DELAY);
    int n = cambot_auth_tokens_json(&state, me, out, sizeof out);
    xSemaphoreGive(lock);
    if (n < 0) {
        return httpd_resp_send_500(req);
    }
    return reply(req, "200 OK", out);
}

static esp_err_t tokens_delete(httpd_req_t *req) {
    if (!request_identity(req)) {
        return unauthorized(req);
    }
    const char *prefix = "/api/v1/tokens/";
    char id_text[16];
    const char *tail = req->uri + strlen(prefix);
    size_t len = strcspn(tail, "?");
    if (strncmp(req->uri, prefix, strlen(prefix)) != 0 || len == 0 || len >= sizeof id_text) {
        return reply(req, "404 Not Found", "{\"error\":\"token\"}");
    }
    memcpy(id_text, tail, len);
    id_text[len] = '\0';
    uint32_t id = cambot_auth_parse_id(id_text);
    xSemaphoreTake(lock, portMAX_DELAY);
    bool found = cambot_auth_revoke(&state, id);
    esp_err_t err = found ? save_state() : ESP_OK;
    xSemaphoreGive(lock);
    if (!found) {
        return reply(req, "404 Not Found", "{\"error\":\"token\"}");
    }
    if (err != ESP_OK) {
        load_state(); /* the revoke did not stick; show what is stored */
        return reply(req, "500 Internal Server Error", "{\"error\":\"store\"}");
    }
    printf("auth=token_revoked id=%u\n", (unsigned)id);
    httpd_resp_set_status(req, "204 No Content");
    return httpd_resp_send(req, NULL, 0);
}

void cambot_auth_register(httpd_handle_t server) {
    httpd_uri_t routes[] = {
        {.uri = "/api/v1/tokens", .method = HTTP_GET, .handler = tokens_get},
        {.uri = "/api/v1/tokens", .method = HTTP_POST, .handler = tokens_post},
        {.uri = "/api/v1/tokens/*", .method = HTTP_DELETE, .handler = tokens_delete},
    };
    for (size_t i = 0; i < sizeof routes / sizeof routes[0]; i++) {
        ESP_ERROR_CHECK(httpd_register_uri_handler(server, &routes[i]));
    }
}
