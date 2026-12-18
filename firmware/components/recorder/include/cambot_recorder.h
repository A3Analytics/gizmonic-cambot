#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "cambot_alert.h"
#include "cambot_keyframe.h"
#include "esp_err.h"
#include "esp_http_server.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#define CAMBOT_ROOT "/sdcard/cambot"
#define CAMBOT_NOULS_JSON CAMBOT_ROOT "/nouls.json"
#define CAMBOT_NOUL_JPEG_MAX (80 * 1024)

esp_err_t cambot_recorder_start(SemaphoreHandle_t camera_lock);
void cambot_indexer_start(void);
/* The owner's "keep indexing on across restarts" setting (idx_keep). Set it
 * before cambot_indexer_start: with it on, captions and watch start as they
 * were last switched (kept in NVS); with it off they start off. Either way
 * nothing is indexed until the clock is set (the recorder sends no keyframes
 * before then). */
void cambot_indexer_keep_on(bool keep);
/* Copies the keys; later changes to the caller's strings do not reach the
 * indexer until it is called again. */
void cambot_indexer_set_keys(const char *openai_key, const char *jev_key);

/* The settings page's indexing settings (P-1, I-1), applied at once. */
typedef struct {
    char scene[401];         /* caption prompt context; empty for the default */
    char caption_model[48];
    int daily_cap;           /* indexed frames per UTC day */
    int active_s;            /* keyframe interval with motion */
    int idle_s;              /* without motion; 0 for never */
    int motion_min;          /* per mille */
} cambot_index_settings_t;
void cambot_indexer_configure(const cambot_index_settings_t *settings);
void cambot_indexer_keyframe_rule(cambot_keyframe_rule_t *rule);

/* Ask JEV one watch question (a noul object as JSON, already validated) about
 * the current masked live frame, without alerts. Blocks up to wait_ms while
 * the indexer task runs it. Writes a JSON body to out and returns the HTTP
 * status: 200, 400 (noul), 409 (no JEV key), 502 (model failed), 503 (no
 * frame, masking failed, busy) or 504 (timed out). */
int cambot_noul_test(const char *noul_json, char *out, size_t cap, uint32_t wait_ms);
bool cambot_indexer_enabled(void);
bool cambot_indexer_set_enabled(bool enabled);
bool cambot_jev_enabled(void);
bool cambot_jev_set_enabled(bool enabled);
void cambot_indexer_submit(const uint8_t *jpeg, size_t len, time_t when, uint16_t motion_milli, uint32_t frame,
                            const char *seg);
/* authorized decides each protected request (a valid API token). */
void cambot_http_register(httpd_handle_t server, bool (*authorized)(httpd_req_t *req));
/* Reported as "camera" in GET /api/v1/status: "ok", or "fail" when the
 * sensor did not start at boot. */
void cambot_status_set_camera_ok(bool ok);
bool cambot_sd_ready(void);
/* Card size in MB; false when the card is not mounted or cannot be read. */
bool cambot_sd_space(uint32_t *free_mb, uint32_t *total_mb);
/* Hour folders of video on the card (rec/<day>/<hour>, not rec/unsynced);
 * -1 when the card cannot be read. Lists directories only. */
int cambot_recorder_hours_kept(void);
bool cambot_status_camera_ok(void);
/* Indexed frames today and the daily cap, and the last model failure: a short
 * code (caption_failed or watch_failed), empty for none, and when (Unix s). */
void cambot_index_model_use(int *frames_today, int *frames_cap, char *last_error, size_t error_cap,
                            int64_t *last_error_at);
/* Alerts sent and failed since boot, with the last of each (no web address). */
void cambot_index_alert_log(cambot_alert_log_t *out);
SemaphoreHandle_t cambot_recorder_lock(void);

/* Make the minute being recorded readable up to now. FATFS writes a file's
 * size and last sectors only on sync or close, so another reader sees the open
 * minute as empty. The recorder task does it after its next frame; waits up to
 * wait_ms. Returns at once when no minute is being recorded. */
void cambot_recorder_sync_open_minute(uint32_t wait_ms);

/* Copy the newest recorded JPEG for preview. False until the first frame. */
bool cambot_recorder_peek_jpeg(uint8_t *dst, size_t cap, size_t *out_len);
/* The same, with the frame's sequence number, which goes up by one for each
 * frame the recorder captures. Keys the shared live frame (P-5). */
bool cambot_recorder_peek_jpeg_seq(uint8_t *dst, size_t cap, size_t *out_len, uint32_t *seq);

/* High-performance capture mode. Boots disabled when the SD flag is absent. */
bool cambot_perf_enabled(void);
bool cambot_perf_set_enabled(bool enabled);
unsigned cambot_perf_capture_ms(void);

/* Copy the newest index record. Returns false when the card has none yet. */
bool cambot_index_copy_latest(char *dst, size_t cap);

/* JSON array of the newest index records kept in RAM. Caller frees it. */
char *cambot_index_recent_json(const char *query);

/* One short page of the on-card index, oldest first. cursor is empty or
 * "YYYY-MM-DD/HH.jsonl:byte". Caller frees the JSON object. NULL on failure. */
char *cambot_index_read_page(const char *cursor, int limit);

/* Minute frame counts, and each minute's highest motion_milli (motion_max may
 * be NULL), kept in RAM since boot. The first minute since boot is only partly
 * in RAM: its motion is CAMBOT_FOOTAGE_MOTION_UNKNOWN. Returns how many minutes were written. */
int cambot_recorder_minutes(time_t start, time_t end, time_t *minutes, uint16_t *frames, uint16_t *motion_max,
                            int cap);
