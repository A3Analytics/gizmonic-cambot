/* Shared masked live frame (requirement P-5): the ESP-IDF side of
 * live_frame.c.
 *
 * esp_http_server runs every handler on its one task, so requests that wait
 * on a face search (about 1 to 1.5 s with the accurate model) would queue
 * behind each other, and each would search a newer recorder frame. Instead
 * the handler decides at once, under `mutex`:
 *
 *   HIT    the cache holds this frame: send it from the handler.
 *   FILL   no search running: hand the request to the "live" task, which
 *          masks this frame, stores it, and sends it.
 *   JOIN   a search is running: hand the request to the live task, which
 *          sends the result of that search once it finishes.
 *   BYPASS masking is off: send the frame unchanged from the handler.
 *
 * The HTTP task stays free for other requests while a search runs, and every
 * viewer that asks during it shares the one search. The live task only waits
 * for the privacy worker and sends; the recorder never waits on it. */

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "cambot_live_frame.h"
#include "cambot_privacy.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#if CONFIG_CAMBOT_PRIVACY
#define LIVE_WAIT_MS (CONFIG_CAMBOT_PRIVACY_TIMEOUT_MS + 1000)
#else
#define LIVE_WAIT_MS 1000
#endif
#define LIVE_QUEUE_LEN 8
/* Same priority as the HTTP server task, which sent these frames before. */
#define LIVE_PRIO 5
#define LIVE_STACK 6144
#define LIVE_LOG_EVERY 50

typedef struct {
    httpd_req_t *req; /* async copy */
    cambot_live_action_t action;
    uint32_t seq;
    uint32_t generation; /* JOIN */
    uint8_t *jpeg;       /* FILL: the recorder frame, PSRAM, owned */
    size_t len;
} live_item_t;

static portMUX_TYPE init_lock = portMUX_INITIALIZER_UNLOCKED;
static bool init_done;
static SemaphoreHandle_t mutex;
static QueueHandle_t queue;
static cambot_live_cache_t cache;
static uint32_t requests;

static void *psram_alloc(size_t size) {
    return heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

/* Reuse a masked frame up to this old, so any number of viewers cost at most
 * one face search per LIVE_REUSE_MS. Viewers poll every 2 s. */
#define LIVE_REUSE_MS 1000

static uint32_t now_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void send_headers(httpd_req_t *req, const char *how, uint32_t seq, char *seq_buf, size_t seq_cap) {
    snprintf(seq_buf, seq_cap, "%" PRIu32, seq);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Cambot-Preview", "cached");
    httpd_resp_set_hdr(req, "X-Cambot-Live", how);
    httpd_resp_set_hdr(req, "X-Cambot-Frame", seq_buf);
}

static esp_err_t send_dropped(httpd_req_t *req) {
    httpd_resp_set_status(req, "503 Service Unavailable");
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Cambot-Privacy", "dropped");
    return httpd_resp_sendstr(req, "privacy=dropped\n");
}

/* Copy the cached frame under the mutex and send it. Fail closed: no cached
 * frame (the search failed) sends 503. */
static esp_err_t send_cached(httpd_req_t *req, const char *how) {
    uint8_t *buf = NULL;
    size_t len = 0;
    uint32_t seq = 0;
    char privacy[CAMBOT_LIVE_PRIVACY_MAX];
    xSemaphoreTake(mutex, portMAX_DELAY);
    if (cache.have) {
        buf = psram_alloc(cache.len);
    }
    bool ok = buf && cambot_live_copy(&cache, buf, cache.len, &len, &seq, privacy);
    xSemaphoreGive(mutex);
    if (!ok) {
        heap_caps_free(buf);
        return send_dropped(req);
    }
    char seq_buf[12];
    send_headers(req, how, seq, seq_buf, sizeof seq_buf);
    httpd_resp_set_type(req, "image/jpeg");
    httpd_resp_set_hdr(req, "X-Cambot-Privacy", privacy);
    esp_err_t err = httpd_resp_send(req, (const char *)buf, (ssize_t)len);
    heap_caps_free(buf);
    return err;
}

static void log_stats(void) {
    cambot_live_cache_t s;
    xSemaphoreTake(mutex, portMAX_DELAY);
    s = cache;
    uint32_t n = ++requests;
    xSemaphoreGive(mutex);
    if (n == 1 || n % LIVE_LOG_EVERY == 0) {
        printf("live=stats requests=%" PRIu32 " searches=%" PRIu32 " hits=%" PRIu32 " joins=%" PRIu32
               " failures=%" PRIu32 " bypassed=%" PRIu32 "\n",
               n, s.searches, s.hits, s.joins, s.failures, s.bypassed);
    }
}

/* FILL: mask the frame, store it for the joiners and later requests, send. */
static esp_err_t serve_fill(httpd_req_t *req, const uint8_t *jpeg, size_t len, uint32_t seq) {
    cambot_privacy_frame_t safe;
    esp_err_t err = cambot_privacy_filter(jpeg, len, &safe);
    bool ok = err == ESP_OK;
    /* PASS means masking was turned off during the search: send, never cache. */
    bool cacheable = ok && safe.outcome != CAMBOT_PRIVACY_PASS;
    const char *privacy = ok ? cambot_privacy_outcome_name(safe.outcome) : NULL;
    xSemaphoreTake(mutex, portMAX_DELAY);
    cambot_live_set_time(&cache, now_ms());
    cambot_live_finish(&cache, seq, ok, cacheable, ok ? safe.jpeg : NULL, ok ? safe.len : 0, privacy);
    xSemaphoreGive(mutex);
    if (!ok) {
        return send_dropped(req);
    }
    char seq_buf[12];
    send_headers(req, "fill", seq, seq_buf, sizeof seq_buf);
    httpd_resp_set_type(req, "image/jpeg");
    httpd_resp_set_hdr(req, "X-Cambot-Privacy", privacy);
    err = httpd_resp_send(req, (const char *)safe.jpeg, (ssize_t)safe.len);
    cambot_privacy_done(&safe);
    return err;
}

/* JOIN: wait for the running search, then send what it stored. */
static esp_err_t serve_join(httpd_req_t *req, uint32_t generation) {
    TickType_t start = xTaskGetTickCount();
    while (1) {
        xSemaphoreTake(mutex, portMAX_DELAY);
        bool done = cambot_live_joined(&cache, generation);
        xSemaphoreGive(mutex);
        if (done) {
            return send_cached(req, "join");
        }
        if (xTaskGetTickCount() - start > pdMS_TO_TICKS(LIVE_WAIT_MS)) {
            return send_dropped(req);
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

/* Masking is off: this request's own copy, never stored for another. */
static esp_err_t serve_bypass(httpd_req_t *req, const uint8_t *jpeg, size_t len, uint32_t seq) {
    char seq_buf[12];
    send_headers(req, "off", seq, seq_buf, sizeof seq_buf);
    return cambot_privacy_httpd_send_jpeg(req, jpeg, len);
}

static void serve(live_item_t *item) {
    if (item->action == CAMBOT_LIVE_BYPASS) {
        serve_bypass(item->req, item->jpeg, item->len, item->seq);
    } else if (item->action == CAMBOT_LIVE_FILL) {
        serve_fill(item->req, item->jpeg, item->len, item->seq);
    } else {
        serve_join(item->req, item->generation);
    }
    log_stats();
}

static void live_task(void *arg) {
    (void)arg;
    while (1) {
        live_item_t item;
        if (xQueueReceive(queue, &item, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        serve(&item);
        heap_caps_free(item.jpeg);
        httpd_req_async_handler_complete(item.req);
    }
}

static bool live_init(void) {
    portENTER_CRITICAL(&init_lock);
    bool first = !init_done;
    init_done = true;
    portEXIT_CRITICAL(&init_lock);
    if (!first) {
        return mutex && queue;
    }
    cambot_live_init(&cache, psram_alloc, heap_caps_free);
    cache.reuse_ms = LIVE_REUSE_MS;
    SemaphoreHandle_t m = xSemaphoreCreateMutex();
    QueueHandle_t q = xQueueCreate(LIVE_QUEUE_LEN, sizeof(live_item_t));
    if (!m || !q) {
        printf("live=fail err=queue\n");
        return false;
    }
    /* Set before the task starts: it may run at once and read the queue. */
    mutex = m;
    queue = q;
    /* Stack in PSRAM, like the privacy worker: this task never writes flash. */
    if (xTaskCreateWithCaps(live_task, "live", LIVE_STACK, NULL, LIVE_PRIO, NULL, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) !=
            pdPASS &&
        xTaskCreate(live_task, "live", LIVE_STACK, NULL, LIVE_PRIO, NULL) != pdPASS) {
        printf("live=fail err=task\n");
        mutex = NULL;
        queue = NULL;
        return false;
    }
    return true;
}

esp_err_t cambot_privacy_httpd_send_live(httpd_req_t *req, const uint8_t *jpeg, size_t len, uint32_t seq) {
    if (!live_init()) {
        /* No live task: mask this request on its own, as before P-5. */
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_set_hdr(req, "X-Cambot-Preview", "cached");
        return cambot_privacy_httpd_send_jpeg(req, jpeg, len);
    }
    live_item_t item = {.seq = seq};
    xSemaphoreTake(mutex, portMAX_DELAY);
    cambot_live_set_time(&cache, now_ms());
    item.action = cambot_live_begin(&cache, seq, cambot_privacy_enabled(), &item.generation);
    xSemaphoreGive(mutex);

    /* Turning the frame takes a while, so it is left to the live task. */
    if (item.action == CAMBOT_LIVE_BYPASS && !cambot_privacy_turn()) {
        esp_err_t err = serve_bypass(req, jpeg, len, seq);
        log_stats();
        return err;
    }
    if (item.action == CAMBOT_LIVE_HIT) {
        esp_err_t err = send_cached(req, "hit");
        log_stats();
        return err;
    }

    esp_err_t err = ESP_ERR_NO_MEM;
    if (item.action != CAMBOT_LIVE_JOIN) {
        item.jpeg = psram_alloc(len);
        if (item.jpeg) {
            memcpy(item.jpeg, jpeg, len);
            item.len = len;
            err = ESP_OK;
        }
    } else {
        err = ESP_OK;
    }
    if (err == ESP_OK) {
        err = httpd_req_async_handler_begin(req, &item.req);
    }
    if (err == ESP_OK && xQueueSend(queue, &item, 0) == pdTRUE) {
        return ESP_OK;
    }
    /* Could not hand off: serve here, on the HTTP task. */
    if (item.req) {
        httpd_req_async_handler_complete(item.req);
    }
    heap_caps_free(item.jpeg);
    if (item.action == CAMBOT_LIVE_BYPASS) {
        return serve_bypass(req, jpeg, len, seq);
    }
    if (item.action == CAMBOT_LIVE_FILL) {
        return serve_fill(req, jpeg, len, seq);
    }
    return serve_join(req, item.generation);
}

int cambot_privacy_live_json(char *dst, size_t cap) {
    cambot_live_cache_t s = {0};
    uint32_t n = 0;
    if (mutex) {
        xSemaphoreTake(mutex, portMAX_DELAY);
        s = cache;
        n = requests;
        xSemaphoreGive(mutex);
    }
    int w = snprintf(dst, cap,
                     "{\"requests\":%" PRIu32 ",\"searches\":%" PRIu32 ",\"hits\":%" PRIu32 ",\"joins\":%" PRIu32
                     ",\"failures\":%" PRIu32 ",\"bypassed\":%" PRIu32 ",\"frame\":%" PRIu32 "}",
                     n, s.searches, s.hits, s.joins, s.failures, s.bypassed, s.have ? s.seq : 0);
    return w < 0 || (size_t)w >= cap ? -1 : w;
}
