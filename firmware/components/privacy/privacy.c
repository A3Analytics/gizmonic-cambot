#include "cambot_privacy.h"

#include <stdio.h>
#include <string.h>

#include "sdkconfig.h"

const char *cambot_privacy_outcome_name(cambot_privacy_outcome_t outcome) {
    switch (outcome) {
    case CAMBOT_PRIVACY_PASS:
        return "off";
    case CAMBOT_PRIVACY_CLEAR:
        return "clear";
    case CAMBOT_PRIVACY_MASKED:
        return "masked";
    case CAMBOT_PRIVACY_WHOLE:
        return "whole";
    }
    return "unknown";
}

#if !CONFIG_CAMBOT_PRIVACY

void cambot_privacy_start(void) {
}

esp_err_t cambot_privacy_filter(const uint8_t *jpeg, size_t len, cambot_privacy_frame_t *out) {
    if (!jpeg || len == 0 || !out) {
        return ESP_ERR_INVALID_ARG;
    }
    *out = (cambot_privacy_frame_t){.jpeg = jpeg, .len = len, .outcome = CAMBOT_PRIVACY_PASS};
    return ESP_OK;
}

void cambot_privacy_done(cambot_privacy_frame_t *frame) {
    if (frame) {
        frame->jpeg = NULL;
        frame->len = 0;
    }
}

int cambot_privacy_status_json(char *dst, size_t cap) {
    int n = snprintf(dst, cap, "{\"enabled\":false}");
    return n < 0 || (size_t)n >= cap ? -1 : n;
}

bool cambot_privacy_wait_ready(uint32_t timeout_ms) {
    (void)timeout_ms;
    return true;
}

void cambot_privacy_configure(const char *model, bool enabled) {
    (void)model;
    (void)enabled;
}

void cambot_privacy_set_enabled(bool enabled) {
    (void)enabled;
}

bool cambot_privacy_enabled(void) {
    return false;
}

/* No JPEG code in this build, so a quarter turn is not made. */
void cambot_privacy_set_turn(int degrees) {
    (void)degrees;
}

int cambot_privacy_turn(void) {
    return 0;
}

esp_err_t cambot_privacy_filter_upright(const uint8_t *jpeg, size_t len, cambot_privacy_frame_t *out) {
    return cambot_privacy_filter(jpeg, len, out);
}

#else /* CONFIG_CAMBOT_PRIVACY */

#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "scene.h"
#include "privacy_internal.h"

#define FACE_MAX 8
#define QUEUE_LEN 4
/* Below the recorder (4) and indexer (3); the recorder preempts this task. */
#define WORKER_PRIO 2
#define WORKER_CORE 1
#define WORKER_STACK 16384
/* Do not start loading the model unless this much PSRAM is free: an esp-dl
 * allocation failure aborts the firmware. */
#define LOAD_PSRAM_MIN (2 * 1024 * 1024)

typedef enum {
    DET_OFF = 0,
    DET_LOADING,
    DET_READY,
    DET_FAILED,
} detector_state_t;

typedef struct {
    uint8_t *in;
    size_t in_len;
    uint8_t *out; /* re-encoded JPEG, or NULL when the input may be sent */
    size_t out_len;
    cambot_privacy_outcome_t outcome;
    int faces;
    int turn;     /* clockwise degrees */
    bool mask;    /* false: only turn it */
    bool skipped; /* clear by the unchanged-frame check; detector not run */
    esp_err_t err;
    SemaphoreHandle_t done;
    int refs;
} job_t;

static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static QueueHandle_t jobs;
static volatile bool started;
static volatile detector_state_t detector = DET_OFF;
/* Masking on or off (setting face_mask). Off: frames leave unchanged. The
 * detector stays loaded so it can be turned back on at once. */
static volatile bool enabled = true;
/* See cambot_privacy_set_turn(). */
static volatile int turn_degrees;

static struct {
    uint32_t frames, clear, masked, whole, dropped, timeouts, worked;
    uint32_t skipped; /* clear because nothing changed since a checked clear frame */
    uint32_t passed;  /* sent unchanged because masking is off */
    uint32_t last_ms, max_ms;
    uint64_t sum_ms;
    uint32_t last_faces;
    uint32_t load_ms;
    int32_t load_internal_bytes, load_psram_bytes;
} stats;

static void job_release(job_t *job) {
    portENTER_CRITICAL(&lock);
    int left = --job->refs;
    portEXIT_CRITICAL(&lock);
    if (left > 0) {
        return;
    }
    heap_caps_free(job->in);
    if (job->out) {
        cambot_mask_free(job->out);
    }
    if (job->done) {
        vSemaphoreDelete(job->done);
    }
    heap_caps_free(job);
}

/* Nothing to mask: the input may be sent, unless it had to be turned. */
static void finish_unmasked(job_t *job, uint8_t *rgb, int w, int h, cambot_privacy_outcome_t outcome) {
    job->outcome = outcome;
    job->faces = 0;
    if (job->turn) {
        job->err = cambot_mask_encode(rgb, w, h, CONFIG_CAMBOT_PRIVACY_JPEG_QUALITY, &job->out, &job->out_len);
    }
    cambot_mask_free(rgb);
}

static void process(job_t *job) {
    uint8_t *rgb = NULL;
    int w = 0, h = 0;
    job->err = cambot_mask_decode(job->in, job->in_len, job->turn, &rgb, &w, &h);
    if (job->err != ESP_OK) {
        /* Cannot read the frame, so cannot mask it either: drop. */
        return;
    }
    if (!job->mask) {
        finish_unmasked(job, rgb, w, h, CAMBOT_PRIVACY_PASS);
        return;
    }
    int n = -1;
    cambot_face_box_t boxes[FACE_MAX];
#if CONFIG_CAMBOT_PRIVACY_USE_ESPDL
    if (detector == DET_READY) {
#if CONFIG_CAMBOT_PRIVACY_SKIP_UNCHANGED
        /* Worker only. The reference is the last frame the detector found
         * clear; any frame with faces clears it, so faces are always rechecked. */
        static cambot_scene_grid_t ref, now;
        static bool have_ref;
        static int64_t ref_us;
        static int ref_turn;
        if (ref_turn != job->turn) {
            have_ref = false; /* another way up: the detector may see faces it missed */
            ref_turn = job->turn;
        }
        cambot_scene_grid(rgb, w, h, &now);
        uint32_t since_ms = (uint32_t)((esp_timer_get_time() - ref_us) / 1000);
        int diff = have_ref ? cambot_scene_max_diff(&ref, &now) : 255;
        if (cambot_scene_can_skip(have_ref, since_ms, diff, CONFIG_CAMBOT_PRIVACY_CELL_DIFF,
                                   CONFIG_CAMBOT_PRIVACY_RECHECK_MS)) {
            job->skipped = true;
            finish_unmasked(job, rgb, w, h, CAMBOT_PRIVACY_CLEAR);
            return;
        }
        n = cambot_face_detect(rgb, w, h, boxes, FACE_MAX);
        have_ref = n == 0;
        if (have_ref) {
            ref = now;
            ref_us = esp_timer_get_time();
        }
#else
        n = cambot_face_detect(rgb, w, h, boxes, FACE_MAX);
#endif
    }
#endif
    if (n == 0) {
        finish_unmasked(job, rgb, w, h, CAMBOT_PRIVACY_CLEAR);
        return;
    }
    if (n > 0 && n <= FACE_MAX) {
        for (int i = 0; i < n; i++) {
            cambot_mask_face(rgb, w, h, &boxes[i], CONFIG_CAMBOT_PRIVACY_PAD_PCT);
        }
        job->outcome = CAMBOT_PRIVACY_MASKED;
        job->faces = n;
    } else {
        /* No detector, detector error, or a crowd: mask everything. */
        cambot_mask_whole(rgb, w, h);
        job->outcome = CAMBOT_PRIVACY_WHOLE;
        job->faces = n > FACE_MAX ? n : 0;
    }
    job->err = cambot_mask_encode(rgb, w, h, CONFIG_CAMBOT_PRIVACY_JPEG_QUALITY, &job->out, &job->out_len);
    cambot_mask_free(rgb);
}

static void load_detector(void) {
#if CONFIG_CAMBOT_PRIVACY_USE_ESPDL
    if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) < LOAD_PSRAM_MIN) {
        detector = DET_FAILED;
        printf("privacy=fail err=psram_low\n");
        return;
    }
    detector = DET_LOADING;
    size_t internal_before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    size_t psram_before = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    int64_t t0 = esp_timer_get_time();
    esp_err_t err = cambot_face_load();
    stats.load_ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);
    stats.load_internal_bytes = (int32_t)internal_before - (int32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    stats.load_psram_bytes = (int32_t)psram_before - (int32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    detector = err == ESP_OK ? DET_READY : DET_FAILED;
    printf("privacy=%s model=%s load_ms=%u internal=%d psram=%d\n", err == ESP_OK ? "ready" : "fail",
           cambot_face_model_name(), (unsigned)stats.load_ms, (int)stats.load_internal_bytes,
           (int)stats.load_psram_bytes);
#else
    detector = DET_OFF;
    printf("privacy=ready model=none mode=whole\n");
#endif
}

static void worker(void *arg) {
    (void)arg;
    load_detector();
    while (1) {
        job_t *job = NULL;
        if (xQueueReceive(jobs, &job, portMAX_DELAY) != pdTRUE || !job) {
            continue;
        }
        portENTER_CRITICAL(&lock);
        bool abandoned = job->refs < 2;
        portEXIT_CRITICAL(&lock);
        if (abandoned) {
            /* The caller timed out while this job sat in the queue. */
            job_release(job);
            continue;
        }
        int64_t t0 = esp_timer_get_time();
        process(job);
        uint32_t ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);
        portENTER_CRITICAL(&lock);
        stats.last_ms = ms;
        stats.max_ms = ms > stats.max_ms ? ms : stats.max_ms;
        stats.sum_ms += ms;
        stats.worked++;
        portEXIT_CRITICAL(&lock);
        xSemaphoreGive(job->done);
        job_release(job);
    }
}

bool cambot_privacy_wait_ready(uint32_t timeout_ms) {
    int64_t end = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
#if CONFIG_CAMBOT_PRIVACY_USE_ESPDL
    /* DET_OFF until the worker begins loading, DET_LOADING while it loads. */
    while (started && (detector == DET_OFF || detector == DET_LOADING)) {
#else
    while (false) {
#endif
        if (esp_timer_get_time() >= end) {
            printf("privacy=wait_timeout\n");
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return detector == DET_READY;
}

void cambot_privacy_configure(const char *model, bool on) {
#if CONFIG_CAMBOT_PRIVACY_USE_ESPDL
    if (!started) {
        cambot_face_choose(model);
    }
#else
    (void)model;
#endif
    enabled = on;
}

void cambot_privacy_set_enabled(bool on) {
    enabled = on;
    printf("privacy=%s\n", on ? "on" : "off");
}

bool cambot_privacy_enabled(void) {
    return enabled;
}

void cambot_privacy_set_turn(int degrees) {
    turn_degrees = degrees == 90 || degrees == 180 || degrees == 270 ? degrees : 0;
}

int cambot_privacy_turn(void) {
    return turn_degrees;
}

void cambot_privacy_start(void) {
    portENTER_CRITICAL(&lock);
    bool first = !started;
    started = true;
    portEXIT_CRITICAL(&lock);
    if (!first) {
        return;
    }
    jobs = xQueueCreate(QUEUE_LEN, sizeof(job_t *));
    if (!jobs) {
        detector = DET_FAILED;
        printf("privacy=fail err=queue\n");
        return;
    }
    /* Stack in PSRAM keeps the 16 KB out of internal RAM, which SD DMA and
     * TLS need. The worker never writes flash, so a PSRAM stack is safe. */
    if (xTaskCreatePinnedToCoreWithCaps(worker, "privacy", WORKER_STACK, NULL, WORKER_PRIO, NULL, WORKER_CORE,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS &&
        xTaskCreatePinnedToCore(worker, "privacy", WORKER_STACK, NULL, WORKER_PRIO, NULL, WORKER_CORE) != pdPASS) {
        detector = DET_FAILED;
        printf("privacy=fail err=task\n");
    }
}

static void count(cambot_privacy_outcome_t outcome, int faces, bool dropped, bool timed_out) {
    portENTER_CRITICAL(&lock);
    stats.frames++;
    if (timed_out) {
        stats.timeouts++;
    }
    if (dropped) {
        stats.dropped++;
    } else if (outcome == CAMBOT_PRIVACY_PASS) {
        stats.passed++;
    } else if (outcome == CAMBOT_PRIVACY_CLEAR) {
        stats.clear++;
    } else if (outcome == CAMBOT_PRIVACY_MASKED) {
        stats.masked++;
    } else if (outcome == CAMBOT_PRIVACY_WHOLE) {
        stats.whole++;
    }
    if (!dropped) {
        stats.last_faces = (uint32_t)(faces < 0 ? 0 : faces);
    }
    portEXIT_CRITICAL(&lock);
}

static esp_err_t filter(const uint8_t *jpeg, size_t len, int turn, cambot_privacy_frame_t *out) {
    if (!out) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof *out);
    if (!jpeg || len < 2 || jpeg[0] != 0xff || jpeg[1] != 0xd8) {
        count(CAMBOT_PRIVACY_WHOLE, 0, true, false);
        return ESP_ERR_INVALID_ARG;
    }
    bool mask = enabled;
    if (!mask && !turn) {
        /* The owner turned masking off: send the frame as it is. */
        out->jpeg = jpeg;
        out->len = len;
        out->outcome = CAMBOT_PRIVACY_PASS;
        count(CAMBOT_PRIVACY_PASS, 0, false, false);
        return ESP_OK;
    }
    cambot_privacy_start();
    if (!jobs) {
        count(CAMBOT_PRIVACY_WHOLE, 0, true, false);
        return ESP_ERR_INVALID_STATE;
    }
    job_t *job = heap_caps_calloc(1, sizeof *job, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t *copy = heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    SemaphoreHandle_t done = xSemaphoreCreateBinary();
    if (!job || !copy || !done) {
        heap_caps_free(job);
        heap_caps_free(copy);
        if (done) {
            vSemaphoreDelete(done);
        }
        count(CAMBOT_PRIVACY_WHOLE, 0, true, false);
        return ESP_ERR_NO_MEM;
    }
    /* The worker reads a copy, so a caller that gives up on timeout can free
     * its own buffer while the worker is still busy. */
    memcpy(copy, jpeg, len);
    job->in = copy;
    job->in_len = len;
    job->turn = turn;
    job->mask = mask;
    job->done = done;
    job->err = ESP_FAIL;
    job->refs = 2;
    TickType_t wait = pdMS_TO_TICKS(CONFIG_CAMBOT_PRIVACY_TIMEOUT_MS);
    TickType_t start = xTaskGetTickCount();
    if (xQueueSend(jobs, &job, wait) != pdTRUE) {
        job->refs = 1; /* the worker never saw it */
        job_release(job);
        count(CAMBOT_PRIVACY_WHOLE, 0, true, true);
        return ESP_ERR_TIMEOUT;
    }
    TickType_t spent = xTaskGetTickCount() - start;
    TickType_t left = spent < wait ? wait - spent : 1;
    if (xSemaphoreTake(done, left) != pdTRUE) {
        job_release(job);
        count(CAMBOT_PRIVACY_WHOLE, 0, true, true);
        return ESP_ERR_TIMEOUT;
    }
    if (job->err != ESP_OK) {
        esp_err_t err = job->err;
        job_release(job);
        count(CAMBOT_PRIVACY_WHOLE, 0, true, false);
        return err;
    }
    out->outcome = job->outcome;
    out->faces = (uint8_t)(job->faces > 255 ? 255 : job->faces);
    if (job->out) {
        out->jpeg = job->out;
        out->len = job->out_len;
    } else if (job->outcome == CAMBOT_PRIVACY_CLEAR && !job->turn) {
        out->jpeg = jpeg;
        out->len = len;
    } else {
        /* A masked or turned outcome without bytes cannot happen; never fall back to clear. */
        job_release(job);
        count(CAMBOT_PRIVACY_WHOLE, 0, true, false);
        return ESP_FAIL;
    }
    out->owned = job;
    count(out->outcome, job->faces, false, false);
    if (job->skipped) {
        portENTER_CRITICAL(&lock);
        stats.skipped++;
        portEXIT_CRITICAL(&lock);
    }
    return ESP_OK;
}

esp_err_t cambot_privacy_filter(const uint8_t *jpeg, size_t len, cambot_privacy_frame_t *out) {
    return filter(jpeg, len, turn_degrees, out);
}

esp_err_t cambot_privacy_filter_upright(const uint8_t *jpeg, size_t len, cambot_privacy_frame_t *out) {
    return filter(jpeg, len, 0, out);
}

void cambot_privacy_done(cambot_privacy_frame_t *frame) {
    if (!frame) {
        return;
    }
    if (frame->owned) {
        job_release((job_t *)frame->owned);
    }
    memset(frame, 0, sizeof *frame);
}

static const char *detector_name(void) {
    switch (detector) {
    case DET_OFF:
        return started ? "none" : "idle";
    case DET_LOADING:
        return "loading";
    case DET_READY:
        return "ready";
    case DET_FAILED:
        return "failed";
    }
    return "unknown";
}

int cambot_privacy_status_json(char *dst, size_t cap) {
    portENTER_CRITICAL(&lock);
    typeof(stats) s = stats;
    portEXIT_CRITICAL(&lock);
    unsigned avg = s.worked ? (unsigned)(s.sum_ms / s.worked) : 0;
    int n = snprintf(dst, cap,
                     "{\"enabled\":%s,\"stage\":\"egress\",\"detector\":\"%s\",\"model\":\"%s\",\"score_pct\":%d,"
                     "\"frames\":%u,\"clear\":%u,\"masked\":%u,\"whole\":%u,\"dropped\":%u,\"timeouts\":%u,\"skipped\":%u,\"passed\":%u,"
                     "\"last_faces\":%u,\"last_ms\":%u,\"avg_ms\":%u,\"max_ms\":%u,"
                     "\"load_ms\":%u,\"load_internal\":%d,\"load_psram\":%d}",
                     enabled ? "true" : "false", detector_name(),
#if CONFIG_CAMBOT_PRIVACY_USE_ESPDL
                     cambot_face_model_name(), CONFIG_CAMBOT_PRIVACY_SCORE_PCT,
#else
                     "none", 0,
#endif
                     (unsigned)s.frames, (unsigned)s.clear, (unsigned)s.masked, (unsigned)s.whole,
                     (unsigned)s.dropped, (unsigned)s.timeouts, (unsigned)s.skipped, (unsigned)s.passed, (unsigned)s.last_faces, (unsigned)s.last_ms, avg,
                     (unsigned)s.max_ms, (unsigned)s.load_ms, (int)s.load_internal_bytes,
                     (int)s.load_psram_bytes);
    return n < 0 || (size_t)n >= cap ? -1 : n;
}

#endif /* CONFIG_CAMBOT_PRIVACY */
