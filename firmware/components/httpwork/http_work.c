/* Slow API requests run on the "httpwork" task; the live view gives way to
 * them. See cambot_http_work.h. */

#include "cambot_http_work.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

#include "cambot_busy.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

/* Requests waiting for the worker. Each holds one of the server's 7 sockets
 * until it is answered, so keep enough free for the live view and status. */
#define WORK_QUEUE_LEN 3
/* Same stack and priority as the HTTP task that ran these handlers before. */
#define WORK_STACK 12288
#define WORK_PRIO 5

typedef struct {
    esp_err_t (*handler)(httpd_req_t *req);
    void *user_ctx;
    char label[CAMBOT_BUSY_LABEL_MAX];
} work_route_t;

typedef struct {
    httpd_req_t *req; /* async copy */
    const work_route_t *route;
    int token;
} work_item_t;

static portMUX_TYPE busy_lock = portMUX_INITIALIZER_UNLOCKED;
static cambot_busy_t busy;
static portMUX_TYPE init_lock = portMUX_INITIALIZER_UNLOCKED;
static bool init_done;
static QueueHandle_t queue;
/* One slow handler at a time, on the worker or (queue full) the HTTP task:
 * they were written to run one at a time. */
static SemaphoreHandle_t run_lock;

static int busy_enter(const char *label) {
    portENTER_CRITICAL(&busy_lock);
    int token = cambot_busy_enter(&busy, label);
    portEXIT_CRITICAL(&busy_lock);
    return token;
}

static void busy_leave(int token) {
    portENTER_CRITICAL(&busy_lock);
    cambot_busy_leave(&busy, token);
    portEXIT_CRITICAL(&busy_lock);
}

static esp_err_t run_route(httpd_req_t *req, const work_route_t *route) {
    req->user_ctx = route->user_ctx;
    if (run_lock) {
        xSemaphoreTake(run_lock, portMAX_DELAY);
    }
    esp_err_t err = route->handler(req);
    if (run_lock) {
        xSemaphoreGive(run_lock);
    }
    return err;
}

static void work_task(void *arg) {
    (void)arg;
    while (1) {
        work_item_t item;
        if (xQueueReceive(queue, &item, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        esp_err_t err = run_route(item.req, item.route);
        if (err != ESP_OK) {
            /* On the HTTP task a failed handler closes its socket; do the same. */
            httpd_sess_trigger_close(item.req->handle, httpd_req_to_sockfd(item.req));
        }
        busy_leave(item.token);
        httpd_req_async_handler_complete(item.req);
    }
}

static bool work_init(void) {
    portENTER_CRITICAL(&init_lock);
    bool first = !init_done;
    init_done = true;
    portEXIT_CRITICAL(&init_lock);
    if (!first) {
        return queue != NULL;
    }
    cambot_busy_init(&busy);
    SemaphoreHandle_t lock = xSemaphoreCreateMutex();
    QueueHandle_t q = xQueueCreate(WORK_QUEUE_LEN, sizeof(work_item_t));
    if (!lock || !q) {
        printf("httpwork=fail err=queue\n");
        return false;
    }
    run_lock = lock;
    queue = q;
    /* Stack in PSRAM, like the live and privacy tasks: these handlers read the
     * card, wait on other tasks and send; none writes flash. */
    if (xTaskCreateWithCaps(work_task, "httpwork", WORK_STACK, NULL, WORK_PRIO, NULL,
                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS &&
        xTaskCreate(work_task, "httpwork", WORK_STACK, NULL, WORK_PRIO, NULL) != pdPASS) {
        printf("httpwork=fail err=task\n");
        queue = NULL;
        return false;
    }
    printf("httpwork=ok queue=%d\n", WORK_QUEUE_LEN);
    return true;
}

/* On the HTTP task: hand the request to the worker, or run it here. */
static esp_err_t trampoline(httpd_req_t *req) {
    const work_route_t *route = req->user_ctx;
    work_item_t item = {.route = route};
    item.token = busy_enter(route->label);
    if (queue && httpd_req_async_handler_begin(req, &item.req) == ESP_OK) {
        if (xQueueSend(queue, &item, 0) == pdTRUE) {
            return ESP_OK;
        }
        httpd_req_async_handler_complete(item.req);
    }
    esp_err_t err = run_route(req, route);
    busy_leave(item.token);
    return err;
}

esp_err_t cambot_work_register(httpd_handle_t server, const httpd_uri_t *uri, const char *label) {
    work_init();
    work_route_t *route = calloc(1, sizeof *route);
    if (!route) {
        return ESP_ERR_NO_MEM;
    }
    route->handler = uri->handler;
    route->user_ctx = uri->user_ctx;
    snprintf(route->label, sizeof route->label, "%s", label ? label : "request");
    httpd_uri_t wrapped = *uri;
    wrapped.handler = trampoline;
    wrapped.user_ctx = route;
    esp_err_t err = httpd_register_uri_handler(server, &wrapped);
    if (err != ESP_OK) {
        free(route);
    }
    return err;
}

bool cambot_work_preempt_live(httpd_req_t *req) {
    char label[CAMBOT_BUSY_LABEL_MAX];
    uint32_t waiting = 0;
    portENTER_CRITICAL(&busy_lock);
    bool paused = cambot_busy_preempt(&busy, label, &waiting);
    portEXIT_CRITICAL(&busy_lock);
    if (!paused) {
        return false;
    }
    char body[192];
    if (cambot_busy_paused_json(label, waiting, body, sizeof body) < 0) {
        snprintf(body, sizeof body, "{\"live\":\"paused\",\"reason\":\"request\"}");
    }
    httpd_resp_set_status(req, "503 Service Unavailable");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Retry-After", "1");
    httpd_resp_set_hdr(req, "X-Cambot-Live", "paused");
    httpd_resp_sendstr(req, body);
    return true;
}

int cambot_work_json(char *dst, size_t cap) {
    portENTER_CRITICAL(&busy_lock);
    cambot_busy_t s = busy;
    portEXIT_CRITICAL(&busy_lock);
    int w = snprintf(dst, cap,
                     "{\"active\":%" PRIu32 ",\"handled\":%" PRIu32 ",\"preempted\":%" PRIu32 ",\"overflow\":%" PRIu32
                     "}",
                     s.active, s.handled, s.preempted, s.overflow);
    return w < 0 || (size_t)w >= cap ? -1 : w;
}
