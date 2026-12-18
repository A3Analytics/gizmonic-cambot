#include "cambot_health.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    char *dst;
    size_t cap;
    size_t len;
    bool overflow;
} out_t;

static void put(out_t *o, const char *fmt, ...) {
    if (o->overflow) {
        return;
    }
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(o->dst + o->len, o->cap - o->len, fmt, args);
    va_end(args);
    if (n < 0 || (size_t)n >= o->cap - o->len) {
        o->overflow = true;
        return;
    }
    o->len += (size_t)n;
}

/* JSON string body: quotes, backslashes and control characters escaped. */
static void put_json_str(out_t *o, const char *s) {
    put(o, "\"");
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') {
            put(o, "\\%c", c);
        } else if (c < 0x20) {
            put(o, "\\u%04x", c);
        } else {
            put(o, "%c", c);
        }
    }
    put(o, "\"");
}

static void put_html_str(out_t *o, const char *s) {
    for (; *s; s++) {
        switch (*s) {
        case '<': put(o, "&lt;"); break;
        case '>': put(o, "&gt;"); break;
        case '&': put(o, "&amp;"); break;
        case '"': put(o, "&quot;"); break;
        case '\'': put(o, "&#39;"); break;
        default: put(o, "%c", *s); break;
        }
    }
}

static const char *b(bool v) {
    return v ? "true" : "false";
}

int cambot_health_problems(const cambot_health_t *h, const char **out, int cap) {
    int n = 0;
#define ADD(cond, code)                \
    do {                               \
        if ((cond) && n < cap) {       \
            out[n++] = (code);         \
        }                              \
    } while (0)
    ADD(!h->configured, "not_configured");
    ADD(!h->camera_ok, "camera_fail");
    ADD(!h->have_rssi, "wifi_down");
    ADD(h->have_rssi && h->rssi < CAMBOT_HEALTH_WEAK_RSSI, "wifi_weak");
    ADD(!h->time_synced, "time_not_synced");
    ADD(!h->sd_present, "no_sd");
    ADD(h->sd_present && !h->sd_ok, "sd_error");
    ADD(h->camera_ok && h->sd_ok && !h->recording, "not_recording");
#undef ADD
    return n;
}

const char *cambot_health_status(const cambot_health_t *h) {
    const char *problems[CAMBOT_HEALTH_PROBLEM_MAX];
    if (!h->configured) {
        return "setup";
    }
    return cambot_health_problems(h, problems, CAMBOT_HEALTH_PROBLEM_MAX) ? "degraded" : "ok";
}

static void put_common(out_t *o, const cambot_health_t *h) {
    const char *problems[CAMBOT_HEALTH_PROBLEM_MAX];
    int count = cambot_health_problems(h, problems, CAMBOT_HEALTH_PROBLEM_MAX);
    put(o, "{\"status\":\"%s\",\"problems\":[", cambot_health_status(h));
    for (int i = 0; i < count; i++) {
        put(o, "%s\"%s\"", i ? "," : "", problems[i]);
    }
    put(o, "],\"id\":");
    put_json_str(o, h->id);
    put(o, ",\"name\":");
    put_json_str(o, h->name);
    put(o, ",\"fw\":");
    put_json_str(o, h->fw);
    put(o, ",\"uptime_s\":%lu,\"rssi\":", (unsigned long)h->uptime_s);
    if (h->have_rssi) {
        put(o, "%d", h->rssi);
    } else {
        put(o, "null");
    }
    put(o, ",\"time_synced\":%s,\"time_source\":", b(h->time_synced));
    put_json_str(o, h->time_source[0] ? h->time_source : "none");
    put(o, ",\"sd\":{\"present\":%s,\"ok\":%s,\"free_mb\":%lu,\"total_mb\":%lu}", b(h->sd_present), b(h->sd_ok), (unsigned long)(h->sd_ok ? h->sd_free_mb : 0),
        (unsigned long)(h->sd_ok ? h->sd_total_mb : 0));
    double fps = h->fps < 0 ? 0 : h->fps;
    put(o, ",\"camera_ok\":%s,\"recording\":%s,\"fps\":%.1f,\"face_mask\":%s,\"configured\":%s", b(h->camera_ok),
        b(h->recording), fps, b(h->face_mask), b(h->configured));
}

static void put_alert(out_t *o, const char *name, const cambot_health_alert_t *a) {
    put(o, ",\"%s\":", name);
    if (!a->at) {
        put(o, "null");
        return;
    }
    put(o, "{\"at\":%lld,\"noul\":", (long long)a->at);
    put_json_str(o, a->noul);
    put(o, ",\"when\":");
    put_json_str(o, a->when);
    put(o, ",\"status\":");
    if (a->http_status > 0) {
        put(o, "%d", a->http_status);
    } else {
        put(o, "null");
    }
    put(o, ",\"latency_ms\":");
    if (a->latency_ms >= 0) {
        put(o, "%d", a->latency_ms);
    } else {
        put(o, "null");
    }
    put(o, ",\"error\":");
    if (a->error[0]) {
        put_json_str(o, a->error);
    } else {
        put(o, "null");
    }
    put(o, "}");
}

int cambot_health_json(const cambot_health_t *h, bool detail, char *dst, size_t cap) {
    out_t o = {dst, cap, 0, cap == 0};
    if (!h || !dst) {
        return -1;
    }
    put_common(&o, h);
    if (detail) {
        put(&o, ",\"indexing\":%s,\"watch\":%s,\"hours_kept\":", b(h->indexing), b(h->watch));
        if (h->hours_kept >= 0) {
            put(&o, "%d", h->hours_kept);
        } else {
            put(&o, "null");
        }
        put(&o, ",\"model\":{\"frames_today\":%d,\"frames_cap\":%d,\"last_error\":", h->model_frames_today,
            h->model_frames_cap);
        if (h->last_model_error[0]) {
            put_json_str(&o, h->last_model_error);
            put(&o, ",\"last_error_at\":%lld", (long long)h->last_model_error_at);
        } else {
            put(&o, "null,\"last_error_at\":null");
        }
        put(&o, "},\"memory\":{\"heap_free\":%lu,\"heap_min_free\":%lu,\"psram_free\":%lu}",
            (unsigned long)h->heap_free, (unsigned long)h->heap_min_free, (unsigned long)h->psram_free);
        put(&o, ",\"keep_on\":%s,\"alerts\":{\"sent\":%lu,\"failed\":%lu", b(h->keep_on),
            (unsigned long)h->alerts_sent, (unsigned long)h->alerts_failed);
        put_alert(&o, "last_sent", &h->last_alert);
        put_alert(&o, "last_failure", &h->last_alert_failure);
        put(&o, "}");
    }
    put(&o, "}");
    if (o.overflow) {
        if (cap > 2) {
            snprintf(dst, cap, "{}");
        }
        return -1;
    }
    return (int)o.len;
}

static void row(out_t *o, const char *label, const char *value, bool good) {
    put(o, "<tr><th>%s</th><td class=%s>", label, good ? "g" : "b");
    put_html_str(o, value);
    put(o, "</td></tr>");
}

int cambot_health_html(const cambot_health_t *h, char *dst, size_t cap) {
    out_t o = {dst, cap, 0, cap == 0};
    char text[64];
    if (!h || !dst) {
        return -1;
    }
    const char *status = cambot_health_status(h);
    put(&o,
        "<!DOCTYPE html><html lang=en><head><meta charset=utf-8>"
        "<meta name=viewport content='width=device-width,initial-scale=1'><title>");
    put_html_str(&o, h->name);
    put(&o,
        "</title><style>"
        "body{font:16px/1.5 system-ui,sans-serif;max-width:30rem;margin:2rem auto;padding:0 1rem;color:#222}"
        "h1{font-size:1.4rem;margin:0}p.s{margin:.2rem 0 1rem;font-weight:600}"
        ".ok{color:#1a7f37}.degraded{color:#b35900}.setup{color:#0550ae}"
        "table{border-collapse:collapse;width:100%%}th,td{text-align:left;padding:.3rem .2rem;"
        "border-bottom:1px solid #ddd}th{font-weight:400;color:#555}td.b{color:#b35900}"
        ".n{margin-top:1.2rem;padding:.8rem;background:#f3f4f6;border-radius:.4rem}"
        "</style></head><body><h1>");
    put_html_str(&o, h->name);
    put(&o, "</h1><p class='s %s'>%s</p><table>", status,
        strcmp(status, "ok") == 0 ? "Working" : strcmp(status, "setup") == 0 ? "Not set up yet" : "Needs attention");
    row(&o, "Camera", h->id, true);
    row(&o, "Firmware", h->fw, true);
    unsigned long up = h->uptime_s;
    snprintf(text, sizeof text, "%lud %luh %lum", up / 86400, (up / 3600) % 24, (up / 60) % 60);
    row(&o, "Up for", text, true);
    if (h->have_rssi) {
        snprintf(text, sizeof text, "%d dBm%s", h->rssi, h->rssi < CAMBOT_HEALTH_WEAK_RSSI ? " (weak)" : "");
    } else {
        snprintf(text, sizeof text, "not connected");
    }
    row(&o, "Wi-Fi signal", text, h->have_rssi && h->rssi >= CAMBOT_HEALTH_WEAK_RSSI);
    if (h->time_synced) {
        const char *src = h->time_source;
        snprintf(text, sizeof text, "%s",
                 strcmp(src, "ntp") == 0         ? "set (NTP)"
                 : strcmp(src, "http") == 0      ? "set (web server time)"
                 : strcmp(src, "companion") == 0 ? "set (from the cambot app)"
                                                 : "set");
    } else {
        snprintf(text, sizeof text, "not set yet");
    }
    row(&o, "Clock", text, h->time_synced);
    if (h->sd_ok) {
        snprintf(text, sizeof text, "%lu of %lu MB free", (unsigned long)h->sd_free_mb, (unsigned long)h->sd_total_mb);
    } else {
        snprintf(text, sizeof text, "%s", h->sd_present ? "error" : "no card");
    }
    row(&o, "SD card", text, h->sd_ok);
    if (!h->camera_ok) {
        snprintf(text, sizeof text, "camera sensor failed");
    } else if (h->recording) {
        snprintf(text, sizeof text, "on, %.1f frames/s", h->fps < 0 ? 0 : h->fps);
    } else {
        snprintf(text, sizeof text, "off");
    }
    row(&o, "Recording", text, h->camera_ok && h->recording);
    row(&o, "Face masking", h->face_mask ? "on" : "off", h->face_mask);
    row(&o, "Password", h->configured ? "set" : "not set", h->configured);
    put(&o, "</table><p class=n>");
    if (!h->configured) {
        put(&o,
            "Next: open the <b>cambot</b> app on a computer on this network and choose this camera to set it "
            "up, or connect it by USB and follow the setup guide.");
    } else {
        put(&o, "Open the <b>cambot</b> app for live view.");
    }
    put(&o, "</p></body></html>\n");
    if (o.overflow) {
        dst[0] = '\0';
        return -1;
    }
    return (int)o.len;
}
