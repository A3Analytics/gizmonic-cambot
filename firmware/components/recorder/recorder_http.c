#include "cambot_recorder.h"

#pragma GCC diagnostic ignored "-Wformat-truncation"

#include <dirent.h>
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
#include "cambot_http_work.h"
#include "cambot_idx.h"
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

static int cmp_path(const void *left, const void *right) {
    return strcmp(*(char *const *)left, *(char *const *)right);
}

static char **list_idx(int *count) {
    *count = 0;
    int cap = 0;
    char **paths = NULL;
    DIR *days = opendir(CAMBOT_ROOT "/rec");
    if (!days) {
        return NULL;
    }
    struct dirent *day;
    while ((day = readdir(days)) != NULL) {
        if (day->d_name[0] == '.') {
            continue;
        }
        char day_path[160];
        snprintf(day_path, sizeof day_path, CAMBOT_ROOT "/rec/%s", day->d_name);
        DIR *hours = opendir(day_path);
        if (!hours) {
            char idx[192];
            snprintf(idx, sizeof idx, "%s/unsynced.idx", day_path);
            FILE *probe = fopen(idx, "rb");
            if (probe) {
                fclose(probe);
                if (*count == cap) {
                    cap = cap ? cap * 2 : 8;
                    char **grown = realloc(paths, (size_t)cap * sizeof(char *));
                    if (!grown) {
                        break;
                    }
                    paths = grown;
                }
                paths[(*count)++] = strdup(idx);
            }
            continue;
        }
        struct dirent *hour;
        while ((hour = readdir(hours)) != NULL) {
            if (hour->d_name[0] == '.') {
                continue;
            }
            char hour_path[192];
            snprintf(hour_path, sizeof hour_path, "%s/%s", day_path, hour->d_name);
            DIR *files = opendir(hour_path);
            if (!files) {
                continue;
            }
            struct dirent *file;
            while ((file = readdir(files)) != NULL) {
                size_t name_len = strlen(file->d_name);
                if (name_len < 5 || strcmp(file->d_name + name_len - 4, ".idx") != 0) {
                    continue;
                }
                if (*count == cap) {
                    cap = cap ? cap * 2 : 8;
                    char **grown = realloc(paths, (size_t)cap * sizeof(char *));
                    if (!grown) {
                        closedir(files);
                        closedir(hours);
                        closedir(days);
                        goto done;
                    }
                    paths = grown;
                }
                char full[224];
                snprintf(full, sizeof full, "%s/%s", hour_path, file->d_name);
                paths[(*count)++] = strdup(full);
            }
            closedir(files);
        }
        closedir(hours);
    }
    closedir(days);
done:
    if (paths && *count > 1) {
        qsort(paths, (size_t)*count, sizeof(char *), cmp_path);
    }
    return paths;
}

static void free_paths(char **paths, int count) {
    for (int i = 0; i < count; i++) {
        free(paths[i]);
    }
    free(paths);
}

typedef void (*frame_fn)(const char *mjpg, uint64_t t_ms, uint32_t offset, uint32_t length, void *ctx);

static void read_idx_file(const char *path, frame_fn fn, void *ctx) {
    FILE *idx = fopen(path, "rb");
    if (!idx) {
        return;
    }
    char mjpg[224];
    size_t len = strlen(path);
    if (len < 5 || len >= sizeof mjpg) {
        fclose(idx);
        return;
    }
    memcpy(mjpg, path, len - 4);
    memcpy(mjpg + len - 4, ".mjpg", 6);
    uint8_t raw[18];
    while (fread(raw, 1, sizeof raw, idx) == sizeof raw) {
        uint64_t t_ms;
        uint32_t offset, length;
        memcpy(&t_ms, raw, 8);
        memcpy(&offset, raw + 8, 4);
        memcpy(&length, raw + 12, 4);
        if (!cambot_idx_dated(t_ms)) {
            continue; /* recorded before the clock was set */
        }
        fn(mjpg, t_ms, offset, length, ctx);
    }
    fclose(idx);
}

static void each_synced_frame(frame_fn fn, void *ctx) {
    int count = 0;
    char **paths = list_idx(&count);
    for (int i = 0; i < count; i++) {
        read_idx_file(paths[i], fn, ctx);
    }
    free_paths(paths, count);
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

static char *recordings_json(time_t start, time_t end) {
    /* Counts kept in RAM. Reading the card here blocked the only HTTP task
     * and the live view failed until the scan finished. */
    time_t *minutes = malloc(720 * sizeof(time_t));
    uint16_t *frames = malloc(720 * sizeof(uint16_t));
    if (!minutes || !frames) {
        free(minutes);
        free(frames);
        return NULL;
    }
    int count = cambot_recorder_minutes(start, end, minutes, frames, 720);
    cJSON *rows = cJSON_CreateArray();
    if (!rows) {
        free(minutes);
        free(frames);
        return NULL;
    }
    for (int i = 0; i < count; i++) {
        struct tm utc;
        char stamp[40];
        cJSON *row = cJSON_CreateObject();
        gmtime_r(&minutes[i], &utc);
        strftime(stamp, sizeof stamp, "%Y-%m-%dT%H:%M:00.000Z", &utc);
        cJSON_AddStringToObject(row, "minute", stamp);
        cJSON_AddNumberToObject(row, "frames", frames[i]);
        cJSON_AddItemToArray(rows, row);
    }
    char *printed = cJSON_PrintUnformatted(rows);
    cJSON_Delete(rows);
    free(minutes);
    free(frames);
    return printed;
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

struct nearest_ctx {
    time_t target;
    int64_t gap;
    char mjpg[224];
    uint32_t offset;
    uint32_t length;
    bool found;
};

static void consider_nearest(const char *mjpg, uint64_t t_ms, uint32_t offset, uint32_t length, void *ctx) {
    struct nearest_ctx *best = ctx;
    int64_t gap = (int64_t)(t_ms / 1000) - (int64_t)best->target;
    if (gap < 0) {
        gap = -gap;
    }
    if (!best->found || gap < best->gap) {
        best->found = true;
        best->gap = gap;
        best->offset = offset;
        best->length = length;
        snprintf(best->mjpg, sizeof best->mjpg, "%s", mjpg);
    }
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
    struct nearest_ctx best = {.target = when};
    each_synced_frame(consider_nearest, &best);
    if (!best.found || best.length == 0 || best.length > 200000) {
        httpd_resp_send_404(req);
        return ESP_OK;
    }
    FILE *file = fopen(best.mjpg, "rb");
    if (!file) {
        httpd_resp_send_404(req);
        return ESP_OK;
    }
    uint8_t *jpeg = malloc(best.length);
    if (!jpeg || fseek(file, (long)best.offset, SEEK_SET) != 0 || fread(jpeg, 1, best.length, file) != best.length) {
        free(jpeg);
        fclose(file);
        httpd_resp_send_500(req);
        return ESP_OK;
    }
    fclose(file);
    esp_err_t err = cambot_privacy_httpd_send_jpeg(req, jpeg, best.length);
    free(jpeg);
    return err;
}

struct clip_ctx {
    httpd_req_t *req;
    time_t start;
    time_t end;
    esp_err_t err;
};

static void send_clip_frame(const char *mjpg, uint64_t t_ms, uint32_t offset, uint32_t length, void *ctx) {
    struct clip_ctx *clip = ctx;
    time_t sec = (time_t)(t_ms / 1000);
    if (clip->err != ESP_OK || sec < clip->start || sec > clip->end || length == 0 || length > 200000) {
        return;
    }
    FILE *file = fopen(mjpg, "rb");
    if (!file) {
        return;
    }
    uint8_t *jpeg = malloc(length);
    if (jpeg && fseek(file, (long)offset, SEEK_SET) == 0 && fread(jpeg, 1, length, file) == length) {
        clip->err = cambot_privacy_httpd_send_chunk(clip->req, jpeg, length);
    }
    free(jpeg);
    fclose(file);
}

static esp_err_t clip_get(httpd_req_t *req) {
    if (!authorized(req)) {
        deny(req);
        return ESP_OK;
    }
    time_t start, end;
    if (!query_range(req, &start, &end)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad range");
        return ESP_OK;
    }
    httpd_resp_set_type(req, "multipart/x-mixed-replace");
    struct clip_ctx clip = {.req = req, .start = start, .end = end, .err = ESP_OK};
    each_synced_frame(send_clip_frame, &clip);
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
 * docs/api/camera-openapi.yaml. */
#define RANGE_SCHEMA                                                                                   \
    "{\"type\":\"object\",\"required\":[\"from\",\"to\"],\"properties\":{"                 \
    "\"from\":{\"type\":\"string\",\"description\":\"Start (ISO 8601 UTC or relative such as -1h)\"}," \
    "\"to\":{\"type\":\"string\",\"description\":\"End (ISO 8601 UTC or now)\"}}}"
#define EMPTY_SCHEMA "{\"type\":\"object\",\"properties\":{}}"
static const char *TOOLS =
    "[{\"name\":\"get_status\",\"description\":\"Clock, recording and SD state.\",\"inputSchema\":" EMPTY_SCHEMA "},"
    "{\"name\":\"list_recordings\",\"description\":\"Minutes with frames between two times.\","
    "\"inputSchema\":" RANGE_SCHEMA "},"
    "{\"name\":\"search_index\",\"description\":\"Search recent index records held in RAM.\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"query\":{\"type\":\"string\","
    "\"description\":\"Words to look for in captions and watch answers\"}}}},"
    "{\"name\":\"read_index_page\",\"description\":\"One page of index records from the card.\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"cursor\":{\"type\":\"string\","
    "\"description\":\"Opaque cursor from the previous page; empty for the start\"},"
    "\"limit\":{\"type\":\"integer\",\"minimum\":1,\"default\":40}}}},"
    "{\"name\":\"inspect_window\",\"description\":\"A masked picture for a time window (today: the current frame).\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"from\":{\"type\":\"string\"},"
    "\"to\":{\"type\":\"string\"}}}},"
    "{\"name\":\"make_clip\",\"description\":\"A URL for a masked MJPEG clip of a time range.\","
    "\"inputSchema\":{\"type\":\"object\",\"required\":[\"from\",\"to\"],\"properties\":{"
    "\"from\":{\"type\":\"string\"},\"to\":{\"type\":\"string\"}}}},"
    "{\"name\":\"get_live_frame\",\"description\":\"The current masked frame.\",\"inputSchema\":" EMPTY_SCHEMA "}]";

static cJSON *call_tool(const char *name, cJSON *arguments) {
    if (strcmp(name, "get_status") == 0) {
        char body[192];
        snprintf(body, sizeof body, "{\"time_synced\":%s,\"recording\":%s,\"sd\":\"%s\"}",
                 cambot_time_synced() ? "true" : "false", cambot_sd_ready() ? "true" : "false",
                 cambot_sd_ready() ? "ok" : "none");
        return tool_result(text_content(body), false);
    }
    if (strcmp(name, "make_clip") == 0) {
        const char *from = cJSON_GetStringValue(cJSON_GetObjectItem(arguments, "from"));
        const char *to = cJSON_GetStringValue(cJSON_GetObjectItem(arguments, "to"));
        if (!from || !to) {
            return tool_result(text_content("invalid params"), true);
        }
        char body[256];
        snprintf(body, sizeof body, "{\"clip_url\":\"/api/v1/clip.mjpg?from=%s&to=%s\"}", from, to);
        return tool_result(text_content(body), false);
    }
    if (strcmp(name, "list_recordings") == 0) {
        const char *from = cJSON_GetStringValue(cJSON_GetObjectItem(arguments, "from"));
        const char *to = cJSON_GetStringValue(cJSON_GetObjectItem(arguments, "to"));
        time_t start, end, now = time(NULL);
        if (!from || !to || !cambot_parse_bound(from, now, &start) || !cambot_parse_bound(to, now, &end)) {
            return tool_result(text_content("[]"), true);
        }
        char *printed = recordings_json(start, end);
        cJSON *result = tool_result(text_content(printed ? printed : "[]"), false);
        free(printed);
        return result;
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
            return tool_result(text_content("index page failed"), true);
        }
        cJSON *result = tool_result(text_content(printed), false);
        free(printed);
        return result;
    }
    if (strcmp(name, "get_live_frame") == 0 || strcmp(name, "inspect_window") == 0) {
        uint8_t *jpeg = heap_caps_malloc(120 * 1024, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        size_t jpeg_len = 0;
        if (!jpeg || !cambot_recorder_peek_jpeg(jpeg, 120 * 1024, &jpeg_len) || jpeg_len == 0) {
            free(jpeg);
            SemaphoreHandle_t lock = cambot_recorder_lock();
            if (!lock || xSemaphoreTake(lock, pdMS_TO_TICKS(200)) != pdTRUE) {
                return tool_result(text_content("camera busy"), true);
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
                return tool_result(text_content("no frame"), true);
            }
        }
        cambot_privacy_frame_t safe;
        if (cambot_privacy_filter(jpeg, jpeg_len, &safe) != ESP_OK) {
            free(jpeg);
            return tool_result(text_content("privacy=dropped"), true);
        }
        size_t cap = 0;
        mbedtls_base64_encode(NULL, 0, &cap, safe.jpeg, safe.len);
        unsigned char *encoded = malloc(cap + 1);
        cJSON *content = cJSON_CreateArray();
        if (encoded && mbedtls_base64_encode(encoded, cap, &cap, safe.jpeg, safe.len) == 0) {
            encoded[cap] = '\0';
            cJSON *block = cJSON_CreateObject();
            cJSON_AddStringToObject(block, "type", "image");
            cJSON_AddStringToObject(block, "mimeType", "image/jpeg");
            cJSON_AddStringToObject(block, "data", (char *)encoded);
            cJSON_AddItemToArray(content, block);
        }
        free(encoded);
        cambot_privacy_done(&safe);
        free(jpeg);
        return tool_result(content, false);
    }
    return tool_result(text_content("unknown tool"), true);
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
        cJSON_AddItemToObject(response, "result", result);
    } else if (method && strcmp(method, "tools/list") == 0) {
        cJSON *result = cJSON_CreateObject();
        cJSON *tools = cJSON_Parse(TOOLS);
        cJSON_AddItemToObject(result, "tools", tools ? tools : cJSON_CreateArray());
        cJSON_AddItemToObject(response, "result", result);
    } else if (method && strcmp(method, "tools/call") == 0) {
        cJSON *params = cJSON_GetObjectItem(message, "params");
        const char *name = cJSON_GetStringValue(cJSON_GetObjectItem(params, "name"));
        cJSON *arguments = cJSON_GetObjectItem(params, "arguments");
        cJSON_AddItemToObject(response, "result", call_tool(name ? name : "", arguments));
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
    /* Examples stored before masking existed may still hold faces. */
    err = cambot_privacy_httpd_send_jpeg(req, (const uint8_t *)body, (size_t)size);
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
    if (cambot_privacy_filter((const uint8_t *)body, len, &safe) != ESP_OK) {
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
