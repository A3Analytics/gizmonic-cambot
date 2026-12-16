#include "cambot_recorder.h"

#pragma GCC diagnostic ignored "-Wformat-truncation"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdbool.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cJSON.h"
#include "esp_camera.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "mbedtls/base64.h"
#include "cambot_clock.h"
#include "cambot_footage.h"
#include "cambot_http_work.h"
#include "cambot_noul_check.h"
#include "cambot_privacy.h"
#include "cambot_time.h"

static bool (*check_auth)(httpd_req_t *req);
static bool camera_ok = true;

void cambot_status_set_camera_ok(bool ok) {
    camera_ok = ok;
}

bool cambot_status_camera_ok(void) {
    return camera_ok;
}

static bool authorized(httpd_req_t *req) {
    return check_auth && check_auth(req);
}

static void deny(httpd_req_t *req) {
    httpd_resp_set_status(req, "401 Unauthorized");
    httpd_resp_sendstr(req, "unauthorized\n");
}

#define REC_ROOT CAMBOT_ROOT "/rec"
#define JPEG_MAX 200000

/* A picture from the card, in PSRAM: internal RAM is what the SD driver needs
 * for its DMA buffer. NULL after a failure, which is logged. */
static uint8_t *read_recorded(FILE *file, const cambot_footage_frame_t *frame) {
    if (frame->length > JPEG_MAX) {
        printf("footage=fail err=length length=%u file=%s\n", (unsigned)frame->length, frame->mjpg);
        return NULL;
    }
    uint8_t *jpeg = heap_caps_malloc(frame->length, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    errno = 0;
    if (!jpeg || fseek(file, (long)frame->offset, SEEK_SET) != 0 ||
        fread(jpeg, 1, frame->length, file) != frame->length) {
        printf("footage=fail err=%s errno=%d offset=%u length=%u file=%s\n", jpeg ? "read" : "memory", errno,
               (unsigned)frame->offset, (unsigned)frame->length, frame->mjpg);
        free(jpeg);
        return NULL;
    }
    return jpeg;
}

static void log_footage_errors(const char *what, const cambot_footage_report_t *report) {
    if (report->errors == 0) {
        return;
    }
    printf("footage=fail what=%s errors=%u errno=%d file=%s internal_free=%u internal_block=%u\n", what,
           report->errors, report->err, report->path,
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA));
}

static esp_err_t send_text(httpd_req_t *req, const char *status, const char *text) {
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, text);
}

static esp_err_t send_card_failed(httpd_req_t *req) {
    return send_text(req, "503 Service Unavailable", "could not read the SD card\n");
}

/* Frames up to end are about to be read: include the minute still open. */
static void sync_if_recent(time_t end) {
    time_t now = time(NULL);
    if (end >= now - now % 60) {
        cambot_recorder_sync_open_minute(2000);
    }
}

static bool query_range(httpd_req_t *req, time_t *start, time_t *end) {
    char query[256];
    char from[80];
    char to[80];
    if (httpd_req_get_url_query_str(req, query, sizeof query) != ESP_OK) {
        return false;
    }
    if (httpd_query_key_value(query, "from", from, sizeof from) != ESP_OK ||
        httpd_query_key_value(query, "to", to, sizeof to) != ESP_OK) {
        return false;
    }
    time_t now = time(NULL);
    return cambot_parse_bound(from, now, start) && cambot_parse_bound(to, now, end);
}

/* Rows as {"minute":..,"frames":..,"motion_max":..} text, in PSRAM: 720 cJSON
 * rows would take the internal RAM the SD driver needs. The caller frees it. */
static char *minute_rows(const cambot_footage_minute_t *rows, int count) {
    const size_t cap = (size_t)count * CAMBOT_FOOTAGE_ROW + 3;
    char *text = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!text) {
        return NULL;
    }
    size_t used = 0;
    text[used++] = '[';
    for (int i = 0; i < count; i++) {
        if (i > 0) {
            text[used++] = ',';
        }
        int n = cambot_footage_minute_json(text + used, cap - used, &rows[i]);
        if (n < 0) {
            free(text);
            return NULL;
        }
        used += (size_t)n;
    }
    text[used++] = ']';
    text[used] = '\0';
    return text;
}

/* From RAM. Reading the card here blocked the only HTTP task and the live view
 * failed until the scan finished; recordings/motion reads the card. */
static char *recordings_json(time_t start, time_t end) {
    const int cap = 720;
    const uint32_t caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    time_t *minutes = heap_caps_malloc(cap * sizeof *minutes, caps);
    uint16_t *frames = heap_caps_malloc(cap * sizeof *frames, caps);
    uint16_t *motion = heap_caps_malloc(cap * sizeof *motion, caps);
    cambot_footage_minute_t *rows = heap_caps_malloc(cap * sizeof *rows, caps);
    char *text = NULL;
    if (minutes && frames && motion && rows) {
        int count = cambot_recorder_minutes(start, end, minutes, frames, motion, cap);
        for (int i = 0; i < count; i++) {
            rows[i] = (cambot_footage_minute_t){
                .minute_ms = (uint64_t)minutes[i] * 1000, .frames = frames[i], .motion_max = motion[i]};
        }
        text = minute_rows(rows, count);
    }
    free(minutes);
    free(frames);
    free(motion);
    free(rows);
    return text;
}

static esp_err_t recordings_get(httpd_req_t *req) {
    if (!authorized(req)) {
        deny(req);
        return ESP_OK;
    }
    time_t start, end;
    if (!query_range(req, &start, &end) || end < start) {
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, "[]");
    }
    char *printed = recordings_json(start, end);
    httpd_resp_set_type(req, "application/json");
    esp_err_t err = httpd_resp_sendstr(req, printed ? printed : "[]");
    free(printed);
    return err;
}

/* This task is above the recorder; without a pause it would take the card
 * again before the recorder gets it. */
static void let_recorder_in(void) {
    vTaskDelay(pdMS_TO_TICKS(10) > 0 ? pdMS_TO_TICKS(10) : 1);
}

/* The same rows from the index files on the card, so also for minutes from
 * before the last restart or an older firmware. On the httpwork task. */
static esp_err_t recordings_motion_get(httpd_req_t *req) {
    if (!authorized(req)) {
        deny(req);
        return ESP_OK;
    }
    time_t start, end;
    if (!query_range(req, &start, &end) || start < 0 || end < start ||
        end / 60 - start / 60 >= CAMBOT_FOOTAGE_MOTION_MAX) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad range: at most 60 minutes");
        return ESP_OK;
    }
    if (!cambot_sd_ready()) {
        return send_text(req, "503 Service Unavailable", "no SD card\n");
    }
    sync_if_recent(end);
    cambot_footage_minute_t *rows =
        heap_caps_malloc(CAMBOT_FOOTAGE_MOTION_MAX * sizeof *rows, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!rows) {
        return httpd_resp_send_500(req);
    }
    cambot_footage_report_t report;
    int count = cambot_footage_motion(REC_ROOT, (uint64_t)start * 1000, (uint64_t)end * 1000 + 999, rows,
                                      CAMBOT_FOOTAGE_MOTION_MAX, let_recorder_in, &report);
    log_footage_errors("motion", &report);
    if (count == 0 && report.errors > 0) {
        free(rows);
        return send_card_failed(req);
    }
    char *text = minute_rows(rows, count);
    free(rows);
    if (!text) {
        return httpd_resp_send_500(req);
    }
    char head[48];
    snprintf(head, sizeof head, "{\"errors\":%u,\"minutes\":", report.errors);
    httpd_resp_set_type(req, "application/json");
    esp_err_t err = httpd_resp_sendstr_chunk(req, head);
    err = err == ESP_OK ? httpd_resp_sendstr_chunk(req, text) : err;
    err = err == ESP_OK ? httpd_resp_sendstr_chunk(req, "}") : err;
    err = err == ESP_OK ? httpd_resp_send_chunk(req, NULL, 0) : err;
    free(text);
    return err;
}

static int hex_nibble(char ch) {
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f') {
        return ch - 'a' + 10;
    }
    if (ch >= 'A' && ch <= 'F') {
        return ch - 'A' + 10;
    }
    return -1;
}

static void url_decode(char *text) {
    char *write = text;
    for (char *read = text; *read; read++) {
        if (*read == '%' && hex_nibble(read[1]) >= 0 && hex_nibble(read[2]) >= 0) {
            *write++ = (char)((hex_nibble(read[1]) << 4) | hex_nibble(read[2]));
            read += 2;
            continue;
        }
        *write++ = *read;
    }
    *write = '\0';
}

/* "2026-12-14T15:53:34Z" */
static void utc_stamp(char *dst, size_t cap, time_t t) {
    struct tm utc;
    gmtime_r(&t, &utc);
    strftime(dst, cap, "%Y-%m-%dT%H:%M:%SZ", &utc);
}

/* The recorded picture nearest a time, at most 60 s away, as it is on the card
 * (not masked). The caller frees *jpeg, which is set only for FOUND. */
static cambot_footage_result_t recorded_near(time_t when, cambot_footage_frame_t *frame, uint8_t **jpeg) {
    uint64_t when_ms = when > 0 ? (uint64_t)when * 1000 : 0;
    cambot_footage_report_t report;
    *jpeg = NULL;
    for (int attempt = 0; attempt < 3; attempt++) {
        if (attempt > 0) {
            vTaskDelay(pdMS_TO_TICKS(150)); /* the card or its DMA memory may be back */
        }
        cambot_footage_result_t found =
            cambot_footage_nearest(REC_ROOT, when_ms, CAMBOT_FOOTAGE_NEAREST_MS, frame, &report);
        log_footage_errors("frame", &report);
        if (found == CAMBOT_FOOTAGE_NONE) {
            return found;
        }
        if (found == CAMBOT_FOOTAGE_FAILED) {
            continue;
        }
        FILE *file = fopen(frame->mjpg, "rb");
        if (!file) {
            printf("footage=fail err=open errno=%d file=%s\n", errno, frame->mjpg);
            continue;
        }
        *jpeg = read_recorded(file, frame);
        fclose(file);
        if (*jpeg) {
            return found;
        }
    }
    return CAMBOT_FOOTAGE_FAILED;
}

static esp_err_t frame_at_get(httpd_req_t *req) {
    if (!authorized(req)) {
        deny(req);
        return ESP_OK;
    }
    const char *prefix = "/api/v1/frame/";
    if (strncmp(req->uri, prefix, strlen(prefix)) != 0) {
        httpd_resp_send_404(req);
        return ESP_OK;
    }
    char stamp[80];
    snprintf(stamp, sizeof stamp, "%s", req->uri + strlen(prefix));
    char *dot = strstr(stamp, ".jpg");
    if (dot) {
        *dot = '\0';
    }
    url_decode(stamp);
    time_t when;
    if (!cambot_parse_bound(stamp, time(NULL), &when)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad time");
        return ESP_OK;
    }
    if (!cambot_sd_ready()) {
        return send_text(req, "503 Service Unavailable", "no SD card\n");
    }
    sync_if_recent(when + CAMBOT_FOOTAGE_NEAREST_MS / 1000);
    cambot_footage_frame_t frame;
    uint8_t *jpeg;
    cambot_footage_result_t found = recorded_near(when, &frame, &jpeg);
    if (found == CAMBOT_FOOTAGE_NONE) {
        return send_text(req, "404 Not Found", "no picture within 60 s of that time\n");
    }
    if (found == CAMBOT_FOOTAGE_FAILED) {
        return send_card_failed(req);
    }
    char taken[40];
    utc_stamp(taken, sizeof taken, (time_t)(frame.t_ms / 1000));
    httpd_resp_set_hdr(req, "X-Cambot-Time", taken);
    esp_err_t err = cambot_privacy_httpd_send_jpeg(req, jpeg, frame.length);
    free(jpeg);
    return err;
}

struct clip_ctx {
    httpd_req_t *req;
    FILE *file; /* the minute being sent */
    char path[CAMBOT_FOOTAGE_PATH];
    unsigned sent;
    unsigned failed;
    esp_err_t err;
};

static bool send_clip_frame(const cambot_footage_frame_t *frame, void *ctx) {
    struct clip_ctx *clip = ctx;
    if (strcmp(clip->path, frame->mjpg) != 0) {
        if (clip->file) {
            fclose(clip->file);
        }
        snprintf(clip->path, sizeof clip->path, "%s", frame->mjpg);
        clip->file = fopen(clip->path, "rb");
        if (!clip->file) {
            printf("footage=fail what=clip err=open errno=%d file=%s\n", errno, clip->path);
        }
    }
    if (!clip->file) {
        clip->failed++;
        return true;
    }
    uint8_t *jpeg = read_recorded(clip->file, frame);
    if (!jpeg) {
        clip->failed++;
        clearerr(clip->file);
        return true;
    }
    clip->err = cambot_privacy_httpd_send_chunk(clip->req, jpeg, frame->length);
    clip->sent++;
    free(jpeg);
    return clip->err == ESP_OK;
}

static esp_err_t clip_get(httpd_req_t *req) {
    if (!authorized(req)) {
        deny(req);
        return ESP_OK;
    }
    time_t start, end;
    if (!query_range(req, &start, &end) || start < 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad range");
        return ESP_OK;
    }
    if (!cambot_sd_ready()) {
        return send_text(req, "503 Service Unavailable", "no SD card\n");
    }
    time_t now = time(NULL);
    if (end > now) {
        end = now;
    }
    sync_if_recent(end);
    struct clip_ctx clip = {.req = req, .err = ESP_OK};
    cambot_footage_report_t report = {0};
    httpd_resp_set_type(req, "multipart/x-mixed-replace");
    if (end >= start) {
        cambot_footage_each(REC_ROOT, (uint64_t)start * 1000, (uint64_t)end * 1000 + 999, send_clip_frame, &clip,
                            &report);
    }
    if (clip.file) {
        fclose(clip.file);
    }
    log_footage_errors("clip", &report);
    if (clip.err != ESP_OK) {
        return clip.err; /* the client went away */
    }
    if (clip.sent == 0) {
        /* Nothing is on the wire yet, so the status can still say why. */
        if (report.errors > 0 || clip.failed > 0) {
            return send_card_failed(req);
        }
        return send_text(req, "404 Not Found", "no pictures in that range\n");
    }
    return httpd_resp_send_chunk(req, NULL, 0);
}

static esp_err_t status_get(httpd_req_t *req) {
    if (!authorized(req)) {
        deny(req);
        return ESP_OK;
    }
    char privacy[448];
    if (cambot_privacy_status_json(privacy, sizeof privacy) < 0) {
        snprintf(privacy, sizeof privacy, "null");
    }
    char work[128];
    if (cambot_work_json(work, sizeof work) < 0) {
        snprintf(work, sizeof work, "null");
    }
    char body[768];
    snprintf(body, sizeof body,
             "{\"camera\":\"%s\",\"time_synced\":%s,\"recording\":%s,\"sd\":\"%s\",\"privacy\":%s,"
             "\"slow_requests\":%s}",
             camera_ok ? "ok" : "fail", cambot_time_synced() ? "true" : "false",
             cambot_sd_ready() ? "true" : "false",
             cambot_sd_ready() ? "ok" : "none", privacy, work);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, body);
}

static char *read_body(httpd_req_t *req) {
    if (req->content_len <= 0 || req->content_len > 8192) {
        return NULL;
    }
    char *body = malloc((size_t)req->content_len + 1);
    if (!body) {
        return NULL;
    }
    int got = 0;
    while (got < req->content_len) {
        int n = httpd_req_recv(req, body + got, (size_t)req->content_len - (size_t)got);
        if (n <= 0) {
            free(body);
            return NULL;
        }
        got += n;
    }
    body[got] = '\0';
    return body;
}

static cJSON *tool_result(cJSON *content, bool error) {
    cJSON *result = cJSON_CreateObject();
    cJSON_AddItemToObject(result, "content", content);
    cJSON_AddBoolToObject(result, "isError", error);
    return result;
}

static cJSON *text_content(const char *text) {
    cJSON *block = cJSON_CreateObject();
    cJSON_AddStringToObject(block, "type", "text");
    cJSON_AddStringToObject(block, "text", text);
    cJSON *array = cJSON_CreateArray();
    cJSON_AddItemToArray(array, block);
    return array;
}

/* Names, descriptions and input schemas match x-mcp-tools in
 * docs/api/camera-openapi.yaml. They are written for an agent that knows
 * nothing else about the camera: say what a tool cannot do, and never answer
 * a question about the past with something from now. */
#define TIME_FORMS "ISO 8601 UTC or now, or relative such as -90s, -10m, -2h"
#define RANGE_SCHEMA                                                                \
    "{\"type\":\"object\",\"required\":[\"from\",\"to\"],\"properties\":{"          \
    "\"from\":{\"type\":\"string\",\"description\":\"Start: " TIME_FORMS "\"},"     \
    "\"to\":{\"type\":\"string\",\"description\":\"End: " TIME_FORMS "\"}}}"
#define EMPTY_SCHEMA "{\"type\":\"object\",\"properties\":{}}"
#define LIST_MAX 720
#define INSPECT_MAX 6
#define INSPECT_DEFAULT 4
static const char *INSTRUCTIONS =
    "A fixed camera that records to its own SD card all the time, about 3 pictures a second. Nothing has to be "
    "started. To find out what happened earlier: call get_status for the camera's clock and how far back its video "
    "goes, then inspect_window with from and to to see recorded pictures spread over that time, then again over a "
    "shorter window around anything of interest. Each picture comes with the time it was taken. All times are UTC "
    "unless you give an offset; the camera's clock may differ from another machine's by some seconds. "
    "get_live_frame shows only the present. search_index finds captions, which exist only while indexing is on; "
    "video is recorded either way, so no captions does not mean nothing happened.";
static const char *TOOLS =
    "[{\"name\":\"get_status\",\"description\":\"The camera's clock, whether it is recording, how far back its "
    "video goes, and whether indexing (captions) is on. Call this first.\",\"inputSchema\":" EMPTY_SCHEMA "},"
    "{\"name\":\"list_recordings\",\"description\":\"The minutes that have video on the card between two times, "
    "oldest first, at most the latest 720. frames is left out for minutes from before the camera last "
    "restarted.\",\"inputSchema\":" RANGE_SCHEMA "},"
    "{\"name\":\"search_index\",\"description\":\"Search the captions and watch answers of recent pictures. Finds "
    "nothing when indexing is off (see get_status), although video is still recorded: use inspect_window "
    "then.\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"query\":{\"type\":\"string\","
    "\"description\":\"Words to look for in captions and watch answers\"}}}},"
    "{\"name\":\"read_index_page\",\"description\":\"One page of caption records from the card, oldest first, for "
    "copying the whole index. Holds no pictures, and nothing for times when indexing was off.\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"cursor\":{\"type\":\"string\","
    "\"description\":\"Opaque cursor from the previous page; empty for the start\"},"
    "\"limit\":{\"type\":\"integer\",\"minimum\":1,\"default\":40}}}},"
    "{\"name\":\"inspect_window\",\"description\":\"See the past: recorded pictures from the card, spread evenly "
    "from from to to, each with the time it was taken. With from alone, the one picture nearest that time. Never "
    "returns the live picture. Use a short window to follow a movement.\","
    "\"inputSchema\":{\"type\":\"object\",\"required\":[\"from\"],\"properties\":{"
    "\"from\":{\"type\":\"string\",\"description\":\"Start: " TIME_FORMS "\"},"
    "\"to\":{\"type\":\"string\",\"description\":\"End: " TIME_FORMS ". Leave out for one picture.\"},"
    "\"count\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":6,\"default\":4,"
    "\"description\":\"How many pictures. Each can take several seconds on slow Wi-Fi.\"}}}},"
    "{\"name\":\"make_clip\",\"description\":\"A link to download the video of a time range, for a program or a "
    "person. Returns no pictures; to look at the video yourself use inspect_window. Downloading is slow: allow "
    "8 seconds for each second of video.\",\"inputSchema\":" RANGE_SCHEMA "},"
    "{\"name\":\"get_live_frame\",\"description\":\"The picture at this moment. For any earlier time use "
    "inspect_window.\",\"inputSchema\":" EMPTY_SCHEMA "}]";

static cJSON *tool_error(const char *text) {
    return tool_result(text_content(text), true);
}

static void add_text(cJSON *content, const char *text) {
    cJSON *block = cJSON_CreateObject();
    cJSON_AddStringToObject(block, "type", "text");
    cJSON_AddStringToObject(block, "text", text);
    cJSON_AddItemToArray(content, block);
}

/* Masks the picture if masking is on and adds it. False when it may not or
 * cannot be sent. */
static bool add_picture(cJSON *content, const uint8_t *jpeg, size_t len) {
    cambot_privacy_frame_t safe;
    if (cambot_privacy_filter(jpeg, len, &safe) != ESP_OK) {
        return false;
    }
    size_t cap = 0;
    bool ok = false;
    mbedtls_base64_encode(NULL, 0, &cap, safe.jpeg, safe.len);
    unsigned char *encoded = heap_caps_malloc(cap + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (encoded && mbedtls_base64_encode(encoded, cap, &cap, safe.jpeg, safe.len) == 0) {
        encoded[cap] = '\0';
        cJSON *block = cJSON_CreateObject();
        cJSON_AddStringToObject(block, "type", "image");
        cJSON_AddStringToObject(block, "mimeType", "image/jpeg");
        ok = cJSON_AddStringToObject(block, "data", (char *)encoded) != NULL;
        if (ok) {
            cJSON_AddItemToArray(content, block);
        } else {
            cJSON_Delete(block);
        }
    }
    free(encoded);
    cambot_privacy_done(&safe);
    return ok;
}

/* NULL when text gives a time that can have video; else the error to return. */
static cJSON *past_time(const char *which, const char *text, time_t now, time_t *out) {
    char message[200], stamp[40];
    if (!text || !cambot_parse_bound(text, now, out)) {
        snprintf(message, sizeof message, "%s is missing or is not a time. Use %s, for example 2026-12-14T15:53:34Z.",
                 which, TIME_FORMS);
        return tool_error(message);
    }
    if (*out > now + 1) {
        utc_stamp(stamp, sizeof stamp, now);
        snprintf(message, sizeof message, "%s is in the future: the camera's clock says %s.", which, stamp);
        return tool_error(message);
    }
    return NULL;
}

static cJSON *past_range(cJSON *arguments, time_t now, time_t *start, time_t *end) {
    cJSON *error = past_time("from", cJSON_GetStringValue(cJSON_GetObjectItem(arguments, "from")), now, start);
    if (!error) {
        error = past_time("to", cJSON_GetStringValue(cJSON_GetObjectItem(arguments, "to")), now, end);
    }
    if (!error && *end < *start) {
        error = tool_error("to is before from.");
    }
    return error;
}

static cJSON *card_not_ready(void) {
    if (!cambot_sd_ready()) {
        return tool_error("No SD card, so there is no recorded video. Only get_live_frame works.");
    }
    if (!cambot_time_synced()) {
        return tool_error("The camera's clock is not set yet, so recorded video cannot be found by time. "
                          "Try again in a minute.");
    }
    return NULL;
}

static cJSON *status_tool(void) {
    cJSON *body = cJSON_CreateObject();
    time_t now = time(NULL);
    bool synced = cambot_time_synced(), sd = cambot_sd_ready();
    char stamp[40];
    cJSON_AddBoolToObject(body, "time_synced", synced);
    if (synced) {
        struct tm local;
        utc_stamp(stamp, sizeof stamp, now);
        cJSON_AddStringToObject(body, "now_utc", stamp);
        localtime_r(&now, &local);
        strftime(stamp, sizeof stamp, "%Y-%m-%dT%H:%M:%S%z", &local);
        cJSON_AddStringToObject(body, "now_local", stamp);
    }
    /* The last whole minute or this one, so it is also right soon after boot. */
    time_t minute;
    uint16_t frames;
    bool recent = !synced || cambot_recorder_minutes(now - 60, now, &minute, &frames, NULL, 1) > 0;
    cJSON_AddBoolToObject(body, "recording", sd && camera_ok && recent);
    cJSON_AddStringToObject(body, "sd", sd ? "ok" : "none");
    if (sd) {
        cambot_footage_report_t report;
        uint64_t oldest = cambot_footage_oldest(REC_ROOT, &report);
        log_footage_errors("oldest", &report);
        if (oldest) {
            utc_stamp(stamp, sizeof stamp, (time_t)(oldest / 1000));
            cJSON_AddStringToObject(body, "oldest_video", stamp);
        }
    }
    cJSON_AddBoolToObject(body, "indexing", cambot_indexer_enabled());
    cJSON_AddBoolToObject(body, "faces_masked", cambot_privacy_enabled());
    char *printed = cJSON_PrintUnformatted(body);
    cJSON *result = printed ? tool_result(text_content(printed), false) : tool_error("out of memory");
    free(printed);
    cJSON_Delete(body);
    return result;
}

static cJSON *recordings_tool(cJSON *arguments) {
    time_t start, end, now = time(NULL);
    cJSON *error = card_not_ready();
    error = error ? error : past_range(arguments, now, &start, &end);
    if (error) {
        return error;
    }
    if (end - start > (time_t)(LIST_MAX - 1) * 60) {
        start = end - (time_t)(LIST_MAX - 1) * 60;
    }
    /* Written as text in PSRAM. 720 cJSON rows would take the internal RAM the
     * SD driver needs. A row is at most 56 bytes. */
    const size_t cap = LIST_MAX * 60 + 3;
    uint64_t *minutes = heap_caps_malloc(LIST_MAX * sizeof *minutes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    char *rows = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!minutes || !rows) {
        free(minutes);
        free(rows);
        return tool_error("out of memory");
    }
    cambot_footage_report_t report;
    int count = cambot_footage_minutes(REC_ROOT, (uint64_t)start * 1000, (uint64_t)end * 1000, minutes, LIST_MAX,
                                       &report);
    log_footage_errors("minutes", &report);
    size_t used = (size_t)snprintf(rows, cap, "[");
    for (int i = 0; i < count; i++) {
        char stamp[40], frames_field[24] = "";
        time_t minute = (time_t)(minutes[i] / 1000), counted;
        uint16_t frames;
        utc_stamp(stamp, sizeof stamp, minute);
        if (cambot_recorder_minutes(minute, minute, &counted, &frames, NULL, 1) == 1) {
            snprintf(frames_field, sizeof frames_field, ",\"frames\":%u", frames);
        }
        used += (size_t)snprintf(rows + used, cap - used, "%s{\"minute\":\"%s\"%s}", i ? "," : "", stamp,
                                 frames_field);
    }
    snprintf(rows + used, cap - used, "]");
    free(minutes);
    cJSON *result = count == 0 && report.errors > 0 ? tool_error("Could not read the SD card. Try again.")
                                                    : tool_result(text_content(rows), false);
    free(rows);
    return result;
}

static cJSON *inspect_tool(cJSON *arguments) {
    time_t start, end, now = time(NULL);
    cJSON *to = cJSON_GetObjectItem(arguments, "to");
    cJSON *count_item = cJSON_GetObjectItem(arguments, "count");
    bool single = !to || cJSON_IsNull(to);
    int count = single ? 1 : INSPECT_DEFAULT;
    cJSON *error = card_not_ready();
    if (!error && single) {
        error = past_time("from", cJSON_GetStringValue(cJSON_GetObjectItem(arguments, "from")), now, &start);
        end = start;
    } else if (!error) {
        error = past_range(arguments, now, &start, &end);
    }
    if (!error && !single && count_item && !cJSON_IsNull(count_item)) {
        if (!cJSON_IsNumber(count_item) || count_item->valueint < 1 || count_item->valueint > INSPECT_MAX) {
            error = tool_error("count must be a whole number from 1 to 6.");
        } else {
            count = count_item->valueint;
        }
    }
    if (error) {
        return error;
    }
    sync_if_recent(end + CAMBOT_FOOTAGE_NEAREST_MS / 1000);
    time_t times[INSPECT_MAX];
    count = cambot_spread_times(start, end, count, times);
    cJSON *content = cJSON_CreateArray();
    int shown = 0;
    uint64_t last_ms = 0;
    for (int i = 0; i < count; i++) {
        cambot_footage_frame_t frame;
        uint8_t *jpeg;
        char asked[40], taken[40], line[200];
        utc_stamp(asked, sizeof asked, times[i]);
        cambot_footage_result_t found = recorded_near(times[i], &frame, &jpeg);
        if (found != CAMBOT_FOOTAGE_FOUND) {
            snprintf(line, sizeof line, "%s: %s", asked,
                     found == CAMBOT_FOOTAGE_NONE ? "no video within 60 s of this time."
                                                  : "the SD card could not be read. Try again.");
            add_text(content, line);
            continue;
        }
        if (shown > 0 && frame.t_ms == last_ms) {
            free(jpeg); /* the same picture is nearest to both times */
            continue;
        }
        long off = (long)(frame.t_ms / 1000) - (long)times[i];
        utc_stamp(taken, sizeof taken, (time_t)(frame.t_ms / 1000));
        if (off == 0) {
            snprintf(line, sizeof line, "Recorded picture taken at %s:", taken);
        } else {
            snprintf(line, sizeof line, "Recorded picture taken at %s, %ld s %s the time asked for (%s):", taken,
                     off < 0 ? -off : off, off < 0 ? "before" : "after", asked);
        }
        add_text(content, line);
        if (add_picture(content, jpeg, frame.length)) {
            shown++;
            last_ms = frame.t_ms;
        } else {
            add_text(content, "This picture could not be sent: masking faces failed or memory ran out. Try again.");
        }
        free(jpeg);
    }
    if (shown == 0) {
        add_text(content, "No pictures. list_recordings shows which minutes have video.");
    }
    return tool_result(content, shown == 0);
}

/* The camera's own address as the client wrote it, for links. */
static void base_url(httpd_req_t *req, char *dst, size_t cap) {
    char host[80];
    dst[0] = '\0';
    if (httpd_req_get_hdr_value_str(req, "Host", host, sizeof host) == ESP_OK && host[0] &&
        strspn(host, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-:[]") == strlen(host)) {
        snprintf(dst, cap, "http://%s", host);
    }
}

static cJSON *clip_tool(httpd_req_t *req, cJSON *arguments) {
    time_t start, end;
    cJSON *error = card_not_ready();
    error = error ? error : past_range(arguments, time(NULL), &start, &end);
    if (error) {
        return error;
    }
    char from[40], to[40], base[96], url[240];
    utc_stamp(from, sizeof from, start);
    utc_stamp(to, sizeof to, end);
    base_url(req, base, sizeof base);
    snprintf(url, sizeof url, "%s/api/v1/clip.mjpg?from=%s&to=%s", base, from, to);
    cJSON *body = cJSON_CreateObject();
    cJSON_AddStringToObject(body, "clip_url", url);
    cJSON_AddStringToObject(body, "how",
                            "GET it with the same Authorization header as this MCP connection. The body is JPEG "
                            "pictures back to back; ffmpeg -f mjpeg reads it. To look at the video without "
                            "downloading it, use inspect_window.");
    char *printed = cJSON_PrintUnformatted(body);
    cJSON *result = printed ? tool_result(text_content(printed), false) : tool_error("out of memory");
    free(printed);
    cJSON_Delete(body);
    return result;
}

static cJSON *live_tool(void) {
    uint8_t *jpeg = heap_caps_malloc(120 * 1024, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    size_t jpeg_len = 0;
    if (!jpeg || !cambot_recorder_peek_jpeg(jpeg, 120 * 1024, &jpeg_len) || jpeg_len == 0) {
        free(jpeg);
        SemaphoreHandle_t lock = cambot_recorder_lock();
        if (!lock || xSemaphoreTake(lock, pdMS_TO_TICKS(200)) != pdTRUE) {
            return tool_error("camera busy");
        }
        camera_fb_t *frame = esp_camera_fb_get();
        /* Copy out and let the sensor go before masking. */
        jpeg = frame ? heap_caps_malloc(frame->len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : NULL;
        if (jpeg) {
            memcpy(jpeg, frame->buf, frame->len);
            jpeg_len = frame->len;
        }
        if (frame) {
            esp_camera_fb_return(frame);
        }
        xSemaphoreGive(lock);
        if (!jpeg) {
            return tool_error("no frame");
        }
    }
    cJSON *content = cJSON_CreateArray();
    bool ok = add_picture(content, jpeg, jpeg_len);
    free(jpeg);
    if (!ok) {
        cJSON_Delete(content);
        return tool_error("privacy=dropped");
    }
    return tool_result(content, false);
}

static cJSON *call_tool(httpd_req_t *req, const char *name, cJSON *arguments) {
    if (strcmp(name, "get_status") == 0) {
        return status_tool();
    }
    if (strcmp(name, "make_clip") == 0) {
        return clip_tool(req, arguments);
    }
    if (strcmp(name, "list_recordings") == 0) {
        return recordings_tool(arguments);
    }
    if (strcmp(name, "inspect_window") == 0) {
        return inspect_tool(arguments);
    }
    if (strcmp(name, "get_live_frame") == 0) {
        return live_tool();
    }
    if (strcmp(name, "search_index") == 0) {
        const char *query = cJSON_GetStringValue(cJSON_GetObjectItem(arguments, "query"));
        /* RAM only. The card scan ran on the HTTP task and took the camera offline. */
        char *printed = cambot_index_recent_json(query);
        cJSON *result = tool_result(text_content(printed ? printed : "[]"), false);
        free(printed);
        return result;
    }
    if (strcmp(name, "read_index_page") == 0) {
        const char *cursor = arguments ? cJSON_GetStringValue(cJSON_GetObjectItem(arguments, "cursor")) : NULL;
        cJSON *limit_item = arguments ? cJSON_GetObjectItem(arguments, "limit") : NULL;
        int limit = limit_item && cJSON_IsNumber(limit_item) ? limit_item->valueint : 40;
        /* One short page. The registrar walks these; the live view is served between calls. */
        char *printed = cambot_index_read_page(cursor ? cursor : "", limit);
        if (!printed) {
            return tool_error("index page failed");
        }
        cJSON *result = tool_result(text_content(printed), false);
        free(printed);
        return result;
    }
    return tool_error("unknown tool");
}

static esp_err_t mcp_post(httpd_req_t *req) {
    if (!authorized(req)) {
        deny(req);
        return ESP_OK;
    }
    char *raw = read_body(req);
    cJSON *message = raw ? cJSON_Parse(raw) : NULL;
    free(raw);
    if (!message) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "parse error");
        return ESP_OK;
    }
    const char *method = cJSON_GetStringValue(cJSON_GetObjectItem(message, "method"));
    cJSON *rpc_id = cJSON_GetObjectItem(message, "id");
    if (method && strncmp(method, "notifications/", 14) == 0) {
        cJSON_Delete(message);
        httpd_resp_set_status(req, "202 Accepted");
        return httpd_resp_send(req, "", 0);
    }
    cJSON *response = cJSON_CreateObject();
    cJSON_AddStringToObject(response, "jsonrpc", "2.0");
    if (rpc_id) {
        cJSON_AddItemToObject(response, "id", cJSON_Duplicate(rpc_id, true));
    }
    if (method && strcmp(method, "initialize") == 0) {
        cJSON *result = cJSON_CreateObject();
        cJSON_AddStringToObject(result, "protocolVersion", "2025-03-26");
        cJSON *caps = cJSON_CreateObject();
        cJSON_AddItemToObject(caps, "tools", cJSON_CreateObject());
        cJSON_AddItemToObject(result, "capabilities", caps);
        cJSON *info = cJSON_CreateObject();
        cJSON_AddStringToObject(info, "name", "cambot");
        cJSON_AddStringToObject(info, "version", "0.1.0");
        cJSON_AddItemToObject(result, "serverInfo", info);
        cJSON_AddStringToObject(result, "instructions", INSTRUCTIONS);
        cJSON_AddItemToObject(response, "result", result);
    } else if (method && strcmp(method, "ping") == 0) {
        cJSON_AddItemToObject(response, "result", cJSON_CreateObject());
    } else if (method && strcmp(method, "tools/list") == 0) {
        cJSON *result = cJSON_CreateObject();
        cJSON *tools = cJSON_Parse(TOOLS);
        cJSON_AddItemToObject(result, "tools", tools ? tools : cJSON_CreateArray());
        cJSON_AddItemToObject(response, "result", result);
    } else if (method && strcmp(method, "tools/call") == 0) {
        cJSON *params = cJSON_GetObjectItem(message, "params");
        const char *name = cJSON_GetStringValue(cJSON_GetObjectItem(params, "name"));
        cJSON *arguments = cJSON_GetObjectItem(params, "arguments");
        cJSON_AddItemToObject(response, "result", call_tool(req, name ? name : "", arguments));
    } else {
        cJSON *error = cJSON_CreateObject();
        cJSON_AddNumberToObject(error, "code", -32601);
        cJSON_AddStringToObject(error, "message", "method not found");
        cJSON_AddItemToObject(response, "error", error);
    }
    char *printed = cJSON_PrintUnformatted(response);
    httpd_resp_set_type(req, "application/json");
    esp_err_t err = httpd_resp_sendstr(req, printed ? printed : "{}");
    free(printed);
    cJSON_Delete(response);
    cJSON_Delete(message);
    return err;
}

static esp_err_t indexing_get(httpd_req_t *req) {
    if (!authorized(req)) {
        deny(req);
        return ESP_OK;
    }
    char body[32];
    snprintf(body, sizeof body, "{\"enabled\":%s}", cambot_indexer_enabled() ? "true" : "false");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, body);
}

static void perf_body(char *dst, size_t cap) {
    snprintf(dst, cap,
             "{\"enabled\":%s,\"capture_ms\":%u,\"fflush_every\":%u,\"preview_cached\":true}",
             cambot_perf_enabled() ? "true" : "false", cambot_perf_capture_ms(),
             cambot_perf_enabled() ? 5u : 1u);
}

static esp_err_t perf_get(httpd_req_t *req) {
    if (!authorized(req)) {
        deny(req);
        return ESP_OK;
    }
    char body[128];
    perf_body(body, sizeof body);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, body);
}

static esp_err_t perf_post(httpd_req_t *req) {
    if (!authorized(req)) {
        deny(req);
        return ESP_OK;
    }
    char *raw = read_body(req);
    cJSON *body = raw ? cJSON_Parse(raw) : NULL;
    free(raw);
    cJSON *flag = body ? cJSON_GetObjectItem(body, "enabled") : NULL;
    if (!cJSON_IsBool(flag)) {
        cJSON_Delete(body);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "enabled must be a boolean");
        return ESP_OK;
    }
    if (!cambot_perf_set_enabled(cJSON_IsTrue(flag))) {
        cJSON_Delete(body);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "could not store perf state");
        return ESP_OK;
    }
    cJSON_Delete(body);
    char reply[128];
    perf_body(reply, sizeof reply);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, reply);
}

static esp_err_t indexing_post(httpd_req_t *req) {
    if (!authorized(req)) {
        deny(req);
        return ESP_OK;
    }
    char *raw = read_body(req);
    cJSON *body = raw ? cJSON_Parse(raw) : NULL;
    free(raw);
    cJSON *flag = body ? cJSON_GetObjectItem(body, "enabled") : NULL;
    if (!cJSON_IsBool(flag)) {
        cJSON_Delete(body);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "enabled must be a boolean");
        return ESP_OK;
    }
    if (!cambot_indexer_set_enabled(cJSON_IsTrue(flag))) {
        cJSON_Delete(body);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "could not store indexing state");
        return ESP_OK;
    }
    cJSON_Delete(body);
    char reply[32];
    snprintf(reply, sizeof reply, "{\"enabled\":%s}", cambot_indexer_enabled() ? "true" : "false");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, reply);
}

static esp_err_t latest_get(httpd_req_t *req) {
    if (!authorized(req)) {
        deny(req);
        return ESP_OK;
    }
    char *body = malloc(4096);
    esp_err_t err;
    if (!body) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "could not read index");
        return ESP_OK;
    }
    if (!cambot_index_copy_latest(body, 4096)) {
        free(body);
        httpd_resp_set_status(req, "204 No Content");
        return httpd_resp_send(req, "", 0);
    }
    httpd_resp_set_type(req, "application/json");
    err = httpd_resp_sendstr(req, body);
    free(body);
    return err;
}

static esp_err_t jev_get(httpd_req_t *req) {
    if (!authorized(req)) {
        deny(req);
        return ESP_OK;
    }
    char body[32];
    snprintf(body, sizeof body, "{\"enabled\":%s}", cambot_jev_enabled() ? "true" : "false");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, body);
}

static esp_err_t jev_post(httpd_req_t *req) {
    if (!authorized(req)) {
        deny(req);
        return ESP_OK;
    }
    char *raw = read_body(req);
    cJSON *body = raw ? cJSON_Parse(raw) : NULL;
    free(raw);
    cJSON *flag = body ? cJSON_GetObjectItem(body, "enabled") : NULL;
    if (!cJSON_IsBool(flag)) {
        cJSON_Delete(body);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "enabled must be a boolean");
        return ESP_OK;
    }
    if (!cambot_jev_set_enabled(cJSON_IsTrue(flag))) {
        cJSON_Delete(body);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "could not store jev state");
        return ESP_OK;
    }
    cJSON_Delete(body);
    char reply[32];
    snprintf(reply, sizeof reply, "{\"enabled\":%s}", cambot_jev_enabled() ? "true" : "false");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, reply);
}

static char *read_body_limit(httpd_req_t *req, size_t limit) {
    char *body;
    int got = 0;
    if (req->content_len <= 0 || (size_t)req->content_len > limit) {
        return NULL;
    }
    body = heap_caps_malloc((size_t)req->content_len + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!body) {
        body = malloc((size_t)req->content_len + 1);
    }
    if (!body) {
        return NULL;
    }
    while (got < req->content_len) {
        int n = httpd_req_recv(req, body + got, (size_t)req->content_len - (size_t)got);
        if (n <= 0) {
            free(body);
            return NULL;
        }
        got += n;
    }
    body[got] = '\0';
    return body;
}

static int names_include(cJSON *array, const char *name) {
    cJSON *item = NULL;
    cJSON_ArrayForEach(item, array) {
        const char *have = cJSON_GetStringValue(cJSON_GetObjectItem(item, "name"));
        if (have && strcmp(have, name) == 0) {
            return 1;
        }
    }
    return 0;
}

static const char *nouls_clean(cJSON *root, cJSON **out) {
    cJSON *clean;
    cJSON *item = NULL;
    *out = NULL;
    if (!cJSON_IsArray(root)) {
        return "json array required";
    }
    if (cJSON_GetArraySize(root) > CAMBOT_NOUL_MAX) {
        return "too many nouls";
    }
    clean = cJSON_CreateArray();
    if (!clean) {
        return "could not store nouls";
    }
    cJSON_ArrayForEach(item, root) {
        const char *name;
        const char *label;
        const char *instructions;
        cJSON *copy;
        cJSON *examples;
        cJSON *example = NULL;
        cJSON *copied_examples;
        cJSON *box;
        cJSON *alert;
        const char *url;
        if (!cJSON_IsObject(item)) {
            cJSON_Delete(clean);
            return "each noul must be an object";
        }
        name = cJSON_GetStringValue(cJSON_GetObjectItem(item, "name"));
        label = cJSON_GetStringValue(cJSON_GetObjectItem(item, "label"));
        instructions = cJSON_GetStringValue(cJSON_GetObjectItem(item, "instructions"));
        if (!cambot_noul_name_ok(name) || !cambot_noul_text_ok(label, CAMBOT_NOUL_LABEL_CAP) ||
            !cambot_noul_text_ok(instructions, CAMBOT_NOUL_TEXT_CAP)) {
            cJSON_Delete(clean);
            return "noul name (not \"test\"), label, and instructions are required";
        }
        if (names_include(clean, name)) {
            cJSON_Delete(clean);
            return "noul names must be unique";
        }
        copy = cJSON_CreateObject();
        copied_examples = cJSON_CreateArray();
        cJSON_AddStringToObject(copy, "name", name);
        cJSON_AddStringToObject(copy, "label", label);
        cJSON_AddStringToObject(copy, "instructions", instructions);
        cJSON_AddItemToObject(copy, "examples", copied_examples);
        examples = cJSON_GetObjectItem(item, "examples");
        if (examples && !cJSON_IsArray(examples)) {
            cJSON_Delete(copy);
            cJSON_Delete(clean);
            return "examples must be a list";
        }
        if (cJSON_IsArray(examples) && cJSON_GetArraySize(examples) > CAMBOT_NOUL_EXAMPLE_MAX) {
            cJSON_Delete(copy);
            cJSON_Delete(clean);
            return "too many examples";
        }
        cJSON_ArrayForEach(example, examples) {
            const char *id = cJSON_GetStringValue(cJSON_GetObjectItem(example, "id"));
            const char *polarity = cJSON_GetStringValue(cJSON_GetObjectItem(example, "polarity"));
            cJSON *one;
            if (!cambot_noul_id_ok(id)) {
                cJSON_Delete(copy);
                cJSON_Delete(clean);
                return "example id is invalid";
            }
            if (!cambot_noul_polarity_ok(polarity)) {
                cJSON_Delete(copy);
                cJSON_Delete(clean);
                return "example polarity must be yes or no";
            }
            one = cJSON_CreateObject();
            cJSON_AddStringToObject(one, "id", id);
            cJSON_AddStringToObject(one, "polarity", polarity);
            cJSON_AddItemToArray(copied_examples, one);
        }
        box = cJSON_GetObjectItem(item, "box");
        if (cJSON_IsObject(box)) {
            cJSON *enabled = cJSON_GetObjectItem(box, "enabled");
            const char *color = cJSON_GetStringValue(cJSON_GetObjectItem(box, "color"));
            const char *box_instructions = cJSON_GetStringValue(cJSON_GetObjectItem(box, "instructions"));
            cJSON *copied = cJSON_CreateObject();
            int on = cJSON_IsTrue(enabled);
            if (box_instructions && strlen(box_instructions) >= CAMBOT_NOUL_TEXT_CAP) {
                cJSON_Delete(copied);
                cJSON_Delete(copy);
                cJSON_Delete(clean);
                return "box instructions are too long";
            }
            if (on && !cambot_noul_text_ok(box_instructions, CAMBOT_NOUL_TEXT_CAP)) {
                cJSON_Delete(copied);
                cJSON_Delete(copy);
                cJSON_Delete(clean);
                return "box instructions are required";
            }
            cJSON_AddBoolToObject(copied, "enabled", on);
            cJSON_AddStringToObject(copied, "color", cambot_noul_color_ok(color) ? color : "#16a34a");
            cJSON_AddStringToObject(copied, "instructions", box_instructions ? box_instructions : "");
            cJSON_AddItemToObject(copy, "box", copied);
        }
        alert = cJSON_GetObjectItem(item, "alert");
        url = cJSON_IsObject(alert) ? cJSON_GetStringValue(cJSON_GetObjectItem(alert, "url")) : NULL;
        if (url && url[0]) {
            const char *when = cJSON_GetStringValue(cJSON_GetObjectItem(alert, "when"));
            cJSON *copied;
            if (!cambot_noul_url_ok(url)) {
                cJSON_Delete(copy);
                cJSON_Delete(clean);
                return "alert url must be https";
            }
            if (when && strcmp(when, "yes") != 0 && strcmp(when, "no") != 0) {
                cJSON_Delete(copy);
                cJSON_Delete(clean);
                return "alert when must be yes or no";
            }
            copied = cJSON_CreateObject();
            cJSON_AddStringToObject(copied, "when", when && strcmp(when, "no") == 0 ? "no" : "yes");
            cJSON_AddStringToObject(copied, "url", url);
            cJSON_AddItemToObject(copy, "alert", copied);
        }
        cJSON_AddItemToArray(clean, copy);
    }
    *out = clean;
    return NULL;
}

static esp_err_t nouls_get(httpd_req_t *req) {
    FILE *file;
    char *raw;
    size_t got;
    esp_err_t err;
    if (!authorized(req)) {
        deny(req);
        return ESP_OK;
    }
    file = fopen(CAMBOT_NOULS_JSON, "rb");
    if (!file) {
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, "[]");
    }
    raw = malloc(32769);
    if (!raw) {
        fclose(file);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "could not read nouls");
        return ESP_OK;
    }
    got = fread(raw, 1, 32768, file);
    fclose(file);
    raw[got] = '\0';
    httpd_resp_set_type(req, "application/json");
    err = httpd_resp_sendstr(req, raw);
    free(raw);
    return err;
}

/* ---- One noul at a time (P-1) ---- */

static esp_err_t json_reply(httpd_req_t *req, const char *status, const char *body) {
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, body);
}

/* {"error":code,"detail":detail}; detail is one of nouls_clean's fixed
 * messages, so it needs no escaping beyond quotes. */
static esp_err_t json_error(httpd_req_t *req, const char *status, const char *code, const char *detail) {
    char body[192];
    if (detail) {
        cJSON *obj = cJSON_CreateObject();
        cJSON_AddStringToObject(obj, "error", code);
        cJSON_AddStringToObject(obj, "detail", detail);
        char *printed = obj ? cJSON_PrintUnformatted(obj) : NULL;
        cJSON_Delete(obj);
        snprintf(body, sizeof body, "%s", printed ? printed : "{\"error\":\"noul\"}");
        free(printed);
    } else {
        snprintf(body, sizeof body, "{\"error\":\"%s\"}", code);
    }
    return json_reply(req, status, body);
}

/* The stored list, or an empty array when there is none. NULL when the file
 * cannot be read or parsed. */
static cJSON *nouls_load(void) {
    FILE *file = fopen(CAMBOT_NOULS_JSON, "rb");
    if (!file) {
        return cJSON_CreateArray();
    }
    char *raw = malloc(32769);
    if (!raw) {
        fclose(file);
        return NULL;
    }
    size_t got = fread(raw, 1, 32768, file);
    fclose(file);
    raw[got] = '\0';
    cJSON *list = cJSON_Parse(raw);
    free(raw);
    if (!cJSON_IsArray(list)) {
        cJSON_Delete(list);
        return NULL;
    }
    return list;
}

/* Write a cleaned list atomically. */
static bool nouls_write(cJSON *clean) {
    char *printed = cJSON_PrintUnformatted(clean);
    if (!printed) {
        return false;
    }
    mkdir(CAMBOT_ROOT, 0775);
    FILE *file = fopen(CAMBOT_NOULS_JSON ".tmp", "wb");
    bool ok = file && fputs(printed, file) >= 0;
    if (file) {
        ok = fclose(file) == 0 && ok;
    }
    free(printed);
    if (!ok) {
        return false;
    }
    remove(CAMBOT_NOULS_JSON);
    return rename(CAMBOT_NOULS_JSON ".tmp", CAMBOT_NOULS_JSON) == 0;
}

static int noul_index(cJSON *list, const char *name) {
    int i = 0;
    cJSON *item = NULL;
    cJSON_ArrayForEach(item, list) {
        const char *have = cJSON_GetStringValue(cJSON_GetObjectItem(item, "name"));
        if (have && strcmp(have, name) == 0) {
            return i;
        }
        i++;
    }
    return -1;
}

/* "/api/v1/nouls/<name>" with nothing after the name. */
static bool noul_name_from_uri(const httpd_req_t *req, char *name, size_t cap) {
    const char *prefix = "/api/v1/nouls/";
    size_t plen = strlen(prefix);
    if (strncmp(req->uri, prefix, plen) != 0) {
        return false;
    }
    const char *rest = req->uri + plen;
    size_t len = strcspn(rest, "?");
    if (len == 0 || len >= cap || memchr(rest, '/', len)) {
        return false;
    }
    memcpy(name, rest, len);
    name[len] = '\0';
    return cambot_noul_id_ok(name);
}

/* Clean list, store it, and reply with the noul called name from the
 * cleaned list. */
static esp_err_t store_and_reply(httpd_req_t *req, cJSON *list, const char *name, const char *status) {
    cJSON *clean = NULL;
    const char *error = nouls_clean(list, &clean);
    if (error) {
        cJSON_Delete(clean);
        return json_error(req, "400 Bad Request", "noul", error);
    }
    if (!nouls_write(clean)) {
        cJSON_Delete(clean);
        return json_error(req, "500 Internal Server Error", "store", NULL);
    }
    int at = noul_index(clean, name);
    char *printed = at >= 0 ? cJSON_PrintUnformatted(cJSON_GetArrayItem(clean, at)) : NULL;
    cJSON_Delete(clean);
    if (!printed) {
        return json_error(req, "500 Internal Server Error", "store", NULL);
    }
    esp_err_t err = json_reply(req, status, printed);
    free(printed);
    return err;
}

/* POST /api/v1/nouls: add one noul. */
static esp_err_t noul_post(httpd_req_t *req) {
    if (!authorized(req)) {
        deny(req);
        return ESP_OK;
    }
    char *raw = read_body_limit(req, 4096);
    cJSON *item = raw ? cJSON_Parse(raw) : NULL;
    free(raw);
    const char *name = cJSON_GetStringValue(cJSON_GetObjectItem(item, "name"));
    if (!cJSON_IsObject(item) || !cambot_noul_name_ok(name)) {
        cJSON_Delete(item);
        return json_error(req, "400 Bad Request", "noul", "noul name (not \"test\"), label, and instructions are required");
    }
    cJSON *list = nouls_load();
    if (!list) {
        cJSON_Delete(item);
        return json_error(req, "500 Internal Server Error", "store", NULL);
    }
    if (noul_index(list, name) >= 0) {
        cJSON_Delete(item);
        cJSON_Delete(list);
        return json_error(req, "409 Conflict", "exists", NULL);
    }
    if (cJSON_GetArraySize(list) >= CAMBOT_NOUL_MAX) {
        cJSON_Delete(item);
        cJSON_Delete(list);
        return json_error(req, "409 Conflict", "full", NULL);
    }
    char saved[CAMBOT_NOUL_NAME_MAX + 1];
    snprintf(saved, sizeof saved, "%s", name);
    cJSON_AddItemToArray(list, item);
    esp_err_t err = store_and_reply(req, list, saved, "201 Created");
    cJSON_Delete(list);
    return err;
}

static esp_err_t noul_get_one(httpd_req_t *req, const char *name) {
    cJSON *list = nouls_load();
    if (!list) {
        return json_error(req, "500 Internal Server Error", "store", NULL);
    }
    int at = noul_index(list, name);
    char *printed = at >= 0 ? cJSON_PrintUnformatted(cJSON_GetArrayItem(list, at)) : NULL;
    cJSON_Delete(list);
    if (!printed) {
        return json_error(req, "404 Not Found", "noul", NULL);
    }
    esp_err_t err = json_reply(req, "200 OK", printed);
    free(printed);
    return err;
}

/* PUT /api/v1/nouls/<name>: replace one noul. The body's name, if any, must
 * match the path; examples already stored stay on the card. */
static esp_err_t noul_put_one(httpd_req_t *req, const char *name) {
    char *raw = read_body_limit(req, 4096);
    cJSON *item = raw ? cJSON_Parse(raw) : NULL;
    free(raw);
    if (!cJSON_IsObject(item)) {
        cJSON_Delete(item);
        return json_error(req, "400 Bad Request", "noul", "each noul must be an object");
    }
    const char *body_name = cJSON_GetStringValue(cJSON_GetObjectItem(item, "name"));
    if (body_name && strcmp(body_name, name) != 0) {
        cJSON_Delete(item);
        return json_error(req, "400 Bad Request", "noul", "name must match the path");
    }
    if (!body_name) {
        cJSON_AddStringToObject(item, "name", name);
    }
    cJSON *list = nouls_load();
    if (!list) {
        cJSON_Delete(item);
        return json_error(req, "500 Internal Server Error", "store", NULL);
    }
    int at = noul_index(list, name);
    if (at < 0) {
        cJSON_Delete(item);
        cJSON_Delete(list);
        return json_error(req, "404 Not Found", "noul", NULL);
    }
    cJSON_ReplaceItemInArray(list, at, item);
    esp_err_t err = store_and_reply(req, list, name, "200 OK");
    cJSON_Delete(list);
    return err;
}

static void remove_examples(const char *name) {
    char dir[128];
    snprintf(dir, sizeof dir, CAMBOT_ROOT "/nouls/%s", name);
    DIR *d = opendir(dir);
    if (!d) {
        return;
    }
    struct dirent *entry;
    while ((entry = readdir(d)) != NULL) {
        if (entry->d_name[0] == '.') {
            continue;
        }
        char file[192];
        snprintf(file, sizeof file, "%s/%s", dir, entry->d_name);
        unlink(file);
    }
    closedir(d);
    rmdir(dir);
}

static esp_err_t noul_delete_one(httpd_req_t *req, const char *name) {
    cJSON *list = nouls_load();
    if (!list) {
        return json_error(req, "500 Internal Server Error", "store", NULL);
    }
    int at = noul_index(list, name);
    if (at < 0) {
        cJSON_Delete(list);
        return json_error(req, "404 Not Found", "noul", NULL);
    }
    cJSON_DeleteItemFromArray(list, at);
    bool ok = nouls_write(list);
    cJSON_Delete(list);
    if (!ok) {
        return json_error(req, "500 Internal Server Error", "store", NULL);
    }
    remove_examples(name);
    httpd_resp_set_status(req, "204 No Content");
    return httpd_resp_send(req, NULL, 0);
}

/* POST /api/v1/nouls/test {"name":"tip"} or {"noul":{...}}: ask JEV about
 * the current masked live frame. Nothing is stored and no alert fires. */
static esp_err_t noul_test_post(httpd_req_t *req) {
    char *raw = read_body_limit(req, 4096);
    cJSON *body = raw ? cJSON_Parse(raw) : NULL;
    free(raw);
    const char *name = cJSON_GetStringValue(cJSON_GetObjectItem(body, "name"));
    cJSON *draft = cJSON_GetObjectItem(body, "noul");
    cJSON *list = NULL;
    cJSON *clean = NULL;
    const char *error = NULL;
    if (!cJSON_IsObject(body) || (!name == !cJSON_IsObject(draft))) {
        cJSON_Delete(body);
        return json_error(req, "400 Bad Request", "body", NULL);
    }
    if (name) {
        list = nouls_load();
        int at = list ? noul_index(list, name) : -1;
        if (at < 0) {
            cJSON_Delete(list);
            cJSON_Delete(body);
            return json_error(req, "404 Not Found", "noul", NULL);
        }
        clean = cJSON_DetachItemFromArray(list, at);
        cJSON_Delete(list);
    } else {
        /* Validate the draft as a one-item list. */
        cJSON *one = cJSON_CreateArray();
        cJSON_AddItemToArray(one, cJSON_DetachItemFromObject(body, "noul"));
        error = nouls_clean(one, &list);
        cJSON_Delete(one);
        if (error) {
            cJSON_Delete(list);
            cJSON_Delete(body);
            return json_error(req, "400 Bad Request", "noul", error);
        }
        clean = cJSON_DetachItemFromArray(list, 0);
        cJSON_Delete(list);
    }
    cJSON_Delete(body);
    char *printed = clean ? cJSON_PrintUnformatted(clean) : NULL;
    cJSON_Delete(clean);
    if (!printed) {
        return json_error(req, "500 Internal Server Error", "noul", NULL);
    }
    char *out = malloc(2048);
    if (!out) {
        free(printed);
        return json_error(req, "503 Service Unavailable", "no_mem", NULL);
    }
    int status = cambot_noul_test(printed, out, 2048, 45000);
    free(printed);
    const char *line = status == 200   ? "200 OK"
                       : status == 400 ? "400 Bad Request"
                       : status == 409 ? "409 Conflict"
                       : status == 502 ? "502 Bad Gateway"
                       : status == 504 ? "504 Gateway Timeout"
                       : status == 500 ? "500 Internal Server Error"
                                       : "503 Service Unavailable";
    esp_err_t err = json_reply(req, line, out);
    free(out);
    return err;
}

static esp_err_t nouls_put(httpd_req_t *req) {
    char *raw;
    cJSON *body;
    cJSON *clean = NULL;
    const char *error;
    char *printed;
    FILE *file;
    if (!authorized(req)) {
        deny(req);
        return ESP_OK;
    }
    raw = read_body_limit(req, 32768);
    body = raw ? cJSON_Parse(raw) : NULL;
    free(raw);
    error = body ? nouls_clean(body, &clean) : "invalid json";
    cJSON_Delete(body);
    if (error) {
        cJSON_Delete(clean);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, error);
        return ESP_OK;
    }
    printed = cJSON_PrintUnformatted(clean);
    cJSON_Delete(clean);
    if (!printed) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "could not store nouls");
        return ESP_OK;
    }
    mkdir(CAMBOT_ROOT, 0775);
    file = fopen(CAMBOT_NOULS_JSON ".tmp", "wb");
    if (!file || fputs(printed, file) < 0) {
        if (file) {
            fclose(file);
        }
        free(printed);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "could not store nouls");
        return ESP_OK;
    }
    fclose(file);
    free(printed);
    remove(CAMBOT_NOULS_JSON);
    if (rename(CAMBOT_NOULS_JSON ".tmp", CAMBOT_NOULS_JSON) != 0) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "could not store nouls");
        return ESP_OK;
    }
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

static int example_ids(const httpd_req_t *req, char *name, size_t name_cap, char *id, size_t id_cap) {
    char path[160];
    const char *query = strchr(req->uri, '?');
    size_t length = query ? (size_t)(query - req->uri) : strlen(req->uri);
    const char *prefix = "/api/v1/nouls/";
    const char *rest;
    const char *mark;
    const char *example;
    size_t name_len;
    if (length == 0 || length >= sizeof path || strncmp(req->uri, prefix, strlen(prefix)) != 0) {
        return -1;
    }
    memcpy(path, req->uri, length);
    path[length] = '\0';
    rest = path + strlen(prefix);
    mark = strstr(rest, "/examples/");
    if (!mark || mark == rest) {
        return -1;
    }
    name_len = (size_t)(mark - rest);
    if (name_len == 0 || name_len >= name_cap) {
        return -1;
    }
    memcpy(name, rest, name_len);
    name[name_len] = '\0';
    example = mark + strlen("/examples/");
    if (!example[0] || strchr(example, '/') || strlen(example) >= id_cap) {
        return -1;
    }
    snprintf(id, id_cap, "%s", example);
    if (!cambot_noul_id_ok(name) || !cambot_noul_id_ok(id)) {
        return -1;
    }
    return 0;
}

static void example_path(const char *name, const char *id, char *path, size_t cap) {
    snprintf(path, cap, CAMBOT_ROOT "/nouls/%s/%s.jpg", name, id);
}

static esp_err_t noul_example_get(httpd_req_t *req) {
    char name[32];
    char id[32];
    char path[160];
    FILE *file;
    long size;
    char *body;
    esp_err_t err;
    if (!authorized(req)) {
        deny(req);
        return ESP_OK;
    }
    if (noul_name_from_uri(req, name, sizeof name)) {
        return noul_get_one(req, name);
    }
    if (example_ids(req, name, sizeof name, id, sizeof id) != 0) {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
        return ESP_OK;
    }
    example_path(name, id, path, sizeof path);
    file = fopen(path, "rb");
    if (!file) {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
        return ESP_OK;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "could not read example");
        return ESP_OK;
    }
    size = ftell(file);
    if (size <= 0 || (size_t)size > CAMBOT_NOUL_JPEG_MAX || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
        return ESP_OK;
    }
    body = heap_caps_malloc((size_t)size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!body) {
        body = malloc((size_t)size);
    }
    if (!body || fread(body, 1, (size_t)size, file) != (size_t)size) {
        free(body);
        fclose(file);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "could not read example");
        return ESP_OK;
    }
    fclose(file);
    /* Examples stored before masking existed may still hold faces. They were
     * turned the right way up before they were stored. */
    cambot_privacy_frame_t safe;
    if (cambot_privacy_filter_upright((const uint8_t *)body, (size_t)size, &safe) != ESP_OK) {
        free(body);
        httpd_resp_set_hdr(req, "X-Cambot-Privacy", "dropped");
        return send_text(req, "503 Service Unavailable", "privacy=dropped\n");
    }
    httpd_resp_set_type(req, "image/jpeg");
    httpd_resp_set_hdr(req, "X-Cambot-Privacy", cambot_privacy_outcome_name(safe.outcome));
    err = httpd_resp_send(req, (const char *)safe.jpeg, (ssize_t)safe.len);
    cambot_privacy_done(&safe);
    free(body);
    return err;
}

static esp_err_t noul_example_put(httpd_req_t *req) {
    char name[32];
    char id[32];
    char dir[128];
    char path[160];
    char *body;
    FILE *file;
    size_t len;
    if (!authorized(req)) {
        deny(req);
        return ESP_OK;
    }
    if (noul_name_from_uri(req, name, sizeof name)) {
        return noul_put_one(req, name);
    }
    if (example_ids(req, name, sizeof name, id, sizeof id) != 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "example path is invalid");
        return ESP_OK;
    }
    body = read_body_limit(req, CAMBOT_NOUL_JPEG_MAX);
    len = body ? (size_t)req->content_len : 0;
    if (!body || len < 3 || (unsigned char)body[0] != 0xff || (unsigned char)body[1] != 0xd8) {
        free(body);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "example must be a JPEG under 80KB");
        return ESP_OK;
    }
    cambot_privacy_frame_t safe;
    if (cambot_privacy_filter_upright((const uint8_t *)body, len, &safe) != ESP_OK) {
        free(body);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "privacy check failed; example not stored");
        return ESP_OK;
    }
    if (safe.len > CAMBOT_NOUL_JPEG_MAX) {
        cambot_privacy_done(&safe);
        free(body);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "example is over 80KB after masking faces");
        return ESP_OK;
    }
    mkdir(CAMBOT_ROOT, 0775);
    mkdir(CAMBOT_ROOT "/nouls", 0775);
    snprintf(dir, sizeof dir, CAMBOT_ROOT "/nouls/%s", name);
    mkdir(dir, 0775);
    example_path(name, id, path, sizeof path);
    file = fopen(path, "wb");
    if (!file || fwrite(safe.jpeg, 1, safe.len, file) != safe.len) {
        if (file) {
            fclose(file);
        }
        cambot_privacy_done(&safe);
        free(body);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "could not store example");
        return ESP_OK;
    }
    fclose(file);
    cambot_privacy_done(&safe);
    free(body);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

/* DELETE /api/v1/nouls/<name> (the noul and its examples) or
 * /api/v1/nouls/<name>/examples/<id> (one example image). */
static esp_err_t noul_delete(httpd_req_t *req) {
    char name[32];
    char id[32];
    char path[160];
    if (!authorized(req)) {
        deny(req);
        return ESP_OK;
    }
    if (noul_name_from_uri(req, name, sizeof name)) {
        return noul_delete_one(req, name);
    }
    if (example_ids(req, name, sizeof name, id, sizeof id) != 0) {
        return json_error(req, "404 Not Found", "noul", NULL);
    }
    example_path(name, id, path, sizeof path);
    if (unlink(path) != 0) {
        return json_error(req, "404 Not Found", "example", NULL);
    }
    httpd_resp_set_status(req, "204 No Content");
    return httpd_resp_send(req, NULL, 0);
}

/* POST on /api/v1/nouls/<anything>: only /api/v1/nouls/test. */
static esp_err_t noul_wild_post(httpd_req_t *req) {
    if (!authorized(req)) {
        deny(req);
        return ESP_OK;
    }
    const char *test = "/api/v1/nouls/test";
    size_t n = strlen(test);
    if (strncmp(req->uri, test, n) != 0 || (req->uri[n] != '\0' && req->uri[n] != '?')) {
        return json_error(req, "404 Not Found", "route", NULL);
    }
    return noul_test_post(req);
}

void cambot_http_register(httpd_handle_t server, bool (*authorized_fn)(httpd_req_t *req)) {
    check_auth = authorized_fn;
    httpd_uri_t routes[] = {
        {.uri = "/api/v1/status", .method = HTTP_GET, .handler = status_get},
        {.uri = "/api/v1/recordings", .method = HTTP_GET, .handler = recordings_get},
        {.uri = "/api/v1/index/latest", .method = HTTP_GET, .handler = latest_get},
        {.uri = "/api/v1/indexing", .method = HTTP_GET, .handler = indexing_get},
        {.uri = "/api/v1/indexing", .method = HTTP_POST, .handler = indexing_post},
        {.uri = "/api/v1/perf", .method = HTTP_GET, .handler = perf_get},
        {.uri = "/api/v1/perf", .method = HTTP_POST, .handler = perf_post},
        {.uri = "/api/v1/jev", .method = HTTP_GET, .handler = jev_get},
        {.uri = "/api/v1/jev", .method = HTTP_POST, .handler = jev_post},
        {.uri = "/api/v1/nouls", .method = HTTP_GET, .handler = nouls_get},
        {.uri = "/api/v1/nouls", .method = HTTP_PUT, .handler = nouls_put},
        {.uri = "/api/v1/nouls", .method = HTTP_POST, .handler = noul_post},
        {.uri = "/api/v1/nouls/*", .method = HTTP_GET, .handler = noul_example_get},
        {.uri = "/api/v1/nouls/*", .method = HTTP_PUT, .handler = noul_example_put},
        {.uri = "/api/v1/nouls/*", .method = HTTP_DELETE, .handler = noul_delete},
    };
    for (size_t i = 0; i < sizeof routes / sizeof routes[0]; i++) {
        esp_err_t err = httpd_register_uri_handler(server, &routes[i]);
        if (err != ESP_OK) {
            printf("httpd=route_fail uri=%s err=%s\n", routes[i].uri, esp_err_to_name(err));
        }
    }
    /* Slow routes: they read the card or wait for a model. They run on the
     * httpwork task, so the HTTP task stays free and the live view can say it
     * is paused for them (cambot_http_work.h). */
    static const struct {
        httpd_uri_t uri;
        const char *label;
    } slow[] = {
        {{.uri = "/api/v1/frame/*", .method = HTTP_GET, .handler = frame_at_get}, "frame"},
        {{.uri = "/api/v1/clip.mjpg", .method = HTTP_GET, .handler = clip_get}, "clip"},
        {{.uri = "/api/v1/recordings/motion", .method = HTTP_GET, .handler = recordings_motion_get}, "motion"},
        {{.uri = "/api/v1/nouls/*", .method = HTTP_POST, .handler = noul_wild_post}, "noul_test"},
        {{.uri = "/mcp", .method = HTTP_POST, .handler = mcp_post}, "mcp"},
    };
    for (size_t i = 0; i < sizeof slow / sizeof slow[0]; i++) {
        esp_err_t err = cambot_work_register(server, &slow[i].uri, slow[i].label);
        if (err != ESP_OK) {
            printf("httpd=route_fail uri=%s err=%s\n", slow[i].uri.uri, esp_err_to_name(err));
        }
    }
    printf("httpd=routes recordings,clip,mcp\n");
}
