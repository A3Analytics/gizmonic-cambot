/* The camera clock (requirement P-4), with fallbacks:
 *
 * 1. NTP: the server the DHCP lease offers (option 42), pool.ntp.org and
 *    time.google.com. esp_netif_sntp keeps the DHCP server in slot 0 and puts
 *    the public ones back in slots 1 and 2 after each new address, because
 *    lwIP clears every other slot when DHCP offers one.
 * 2. HTTP: if NTP has not answered after CAMBOT_TIME_HTTP_AFTER_S, HEAD a few
 *    plain-HTTP connectivity-check URLs, read their Date headers, and take
 *    the median offset. Retried with backoff until something sets the clock.
 * 3. The companion: POST /api/v1/time (health_http.c).
 *
 * NTP wins whenever it answers, whatever set the clock before. The decisions
 * and parsing are in timesync.c, which is host tested. */

#include "cambot_time.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/time.h>
#include <time.h>

#include "cambot_tz.h"
#include "esp_http_client.h"
#include "esp_netif_sntp.h"
#include "esp_sntp.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_heap_caps.h"
#include "sdkconfig.h"

#define HTTP_URL_COUNT 3
static const char *const HTTP_URLS[HTTP_URL_COUNT] = {
    "http://connectivitycheck.gstatic.com/generate_204",
    "http://captive.apple.com/hotspot-detect.html",
    "http://www.msftconnecttest.com/connecttest.txt",
};

static volatile cambot_time_source_t source = CAMBOT_TIME_NONE;
static int64_t set_at_ms; /* esp_timer ms when a source last set the clock */
static SemaphoreHandle_t lock;
static bool started;

static int64_t mono_ms(void) {
    return esp_timer_get_time() / 1000;
}

static int64_t wall_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

static void set_wall_ms(int64_t ms) {
    struct timeval tv = {.tv_sec = (time_t)(ms / 1000), .tv_usec = (suseconds_t)((ms % 1000) * 1000)};
    settimeofday(&tv, NULL);
}

static void on_ntp(struct timeval *tv) {
    (void)tv;
    cambot_time_source_t before = source;
    if (lock) {
        xSemaphoreTake(lock, portMAX_DELAY);
    }
    source = CAMBOT_TIME_NTP;
    set_at_ms = mono_ms();
    if (lock) {
        xSemaphoreGive(lock);
    }
    if (before != CAMBOT_TIME_NTP) {
        printf("time=synced source=ntp\n");
    }
}

bool cambot_time_synced(void) {
    return source != CAMBOT_TIME_NONE;
}

cambot_time_source_t cambot_time_source(void) {
    return source;
}

int64_t cambot_time_boot_offset_ms(void) {
    return wall_ms() - mono_ms();
}

bool cambot_time_set_zone(const char *iana) {
    const char *posix = cambot_tz_posix(iana);
    setenv("TZ", posix ? posix : "UTC0", 1);
    tzset();
    printf("time=zone tz=%s%s\n", iana ? iana : "(none)", posix ? "" : " unknown=utc");
    return posix != NULL;
}

/* ---- HTTP Date fallback ---- */

typedef struct {
    int64_t sent_ms;
    int64_t recv_ms;
    int64_t date_s;
    bool have_date;
} probe_t;

static esp_err_t on_http_event(esp_http_client_event_t *event) {
    probe_t *probe = event->user_data;
    if (event->event_id == HTTP_EVENT_HEADERS_SENT) {
        probe->sent_ms = mono_ms();
    } else if (event->event_id == HTTP_EVENT_ON_HEADER && !probe->have_date && event->header_key &&
               strcasecmp(event->header_key, "Date") == 0) {
        probe->recv_ms = mono_ms();
        probe->have_date = cambot_http_date_parse(event->header_value, &probe->date_s);
    }
    return ESP_OK;
}

static bool http_probe(const char *url, int64_t *offset_ms) {
    probe_t probe = {0};
    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_HEAD,
        .timeout_ms = 5000,
        .event_handler = on_http_event,
        .user_data = &probe,
        .disable_auto_redirect = true,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) {
        return false;
    }
    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);
    if (err != ESP_OK || !probe.have_date || probe.sent_ms == 0 || !cambot_time_plausible(probe.date_s)) {
        printf("time=http_fail url=%s err=%s status=%d date=%s\n", url, esp_err_to_name(err), status,
               probe.have_date ? "implausible" : "none");
        return false;
    }
    *offset_ms = cambot_http_date_offset_ms(probe.date_s, probe.sent_ms, probe.recv_ms);
    return true;
}

/* Ask every URL; set the clock from the median. False when none answered or
 * NTP got there first. */
static bool http_sync(void) {
    int64_t offsets[HTTP_URL_COUNT];
    size_t n = 0;
    for (size_t i = 0; i < HTTP_URL_COUNT; i++) {
        if (source == CAMBOT_TIME_NTP) {
            return false;
        }
        if (http_probe(HTTP_URLS[i], &offsets[n])) {
            n++;
        }
    }
    if (n == 0) {
        return false;
    }
    int64_t offset = cambot_median_i64(offsets, n);
    xSemaphoreTake(lock, portMAX_DELAY);
    bool apply = source == CAMBOT_TIME_NONE || source == CAMBOT_TIME_HTTP;
    int64_t was = wall_ms();
    if (apply) {
        set_wall_ms(mono_ms() + offset);
        source = CAMBOT_TIME_HTTP;
        set_at_ms = mono_ms();
    }
    xSemaphoreGive(lock);
    if (apply) {
        printf("time=synced source=http answers=%u step_ms=%lld\n", (unsigned)n,
               (long long)(wall_ms() - was));
    }
    return apply;
}

static void http_fallback_task(void *arg) {
    (void)arg;
    unsigned attempt = 0;
    vTaskDelay(pdMS_TO_TICKS(CAMBOT_TIME_HTTP_AFTER_S * 1000));
    while (1) {
        cambot_time_source_t now = source;
        uint32_t wait_s;
        if (now == CAMBOT_TIME_NTP || now == CAMBOT_TIME_COMPANION) {
            /* NTP keeps itself fresh; the companion sets the time again when
             * it connects. Look again later in case that changes. */
            wait_s = 600;
        } else if (now == CAMBOT_TIME_HTTP && mono_ms() - set_at_ms < (int64_t)CAMBOT_TIME_HTTP_REFRESH_S * 1000) {
            wait_s = (uint32_t)(CAMBOT_TIME_HTTP_REFRESH_S - (mono_ms() - set_at_ms) / 1000) + 1;
        } else if (http_sync()) {
            attempt = 0;
            wait_s = CAMBOT_TIME_HTTP_REFRESH_S;
        } else {
            wait_s = cambot_time_http_backoff_s(attempt++);
            if (source == CAMBOT_TIME_NONE) {
                printf("time=http_retry in_s=%u\n", (unsigned)wait_s);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(wait_s * 1000));
    }
}

/* ---- Companion ---- */

cambot_time_verdict_t cambot_time_set_from_companion(int64_t epoch_ms, int64_t *offset_ms) {
    xSemaphoreTake(lock, portMAX_DELAY);
    int64_t off = wall_ms() - epoch_ms;
    cambot_time_verdict_t verdict = cambot_time_companion_verdict(source, off);
    if (verdict == CAMBOT_TIME_APPLY) {
        set_wall_ms(epoch_ms);
        source = CAMBOT_TIME_COMPANION;
        set_at_ms = mono_ms();
    }
    xSemaphoreGive(lock);
    if (offset_ms) {
        *offset_ms = off;
    }
    printf("time=companion result=%s offset_ms=%lld\n", cambot_time_verdict_name(verdict), (long long)off);
    return verdict;
}

/* ---- Start ---- */

void cambot_time_start(const char *iana) {
    cambot_time_set_zone(iana);
    if (started) {
        return;
    }
    started = true;
    lock = xSemaphoreCreateMutex();
#if CONFIG_CAMBOT_TIME_TEST_DEAD_NTP
    /* Test build: nothing answers, so only the fallbacks can set the clock. */
    esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG("192.0.2.1");
    cfg.server_from_dhcp = false;
    printf("time=start ntp=dead (test build)\n");
#else
    esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(2, ESP_SNTP_SERVER_LIST("pool.ntp.org", "time.google.com"));
    cfg.server_from_dhcp = true;
    cfg.renew_servers_after_new_IP = true;
    cfg.index_of_first_server = 1; /* slot 0 belongs to the DHCP-offered server */
    cfg.ip_event_to_renew = IP_EVENT_STA_GOT_IP;
    printf("time=start ntp=dhcp,pool.ntp.org,time.google.com\n");
#endif
    cfg.wait_for_sync = false;
    cfg.sync_cb = on_ntp;
    esp_err_t err = esp_netif_sntp_init(&cfg);
    if (err != ESP_OK) {
        printf("time=ntp_fail err=%s\n", esp_err_to_name(err));
    }
    /* Stack in PSRAM: internal RAM is kept for the indexer's stack, SD DMA and
     * Wi-Fi. This task only does network I/O, never flash writes. */
    if (xTaskCreatePinnedToCoreWithCaps(http_fallback_task, "time_http", 6144, NULL, 4, NULL, tskNO_AFFINITY,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        printf("time=http_fail err=task\n");
    }
}
