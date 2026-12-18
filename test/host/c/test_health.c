/* Host checks for the health builder (requirement T-3). Run with "dump" to
 * print the three JSON bodies, one per line, for the schema check in
 * test_health.py. */
#include <stdio.h>
#include <string.h>

#include "cambot_health.h"

static int failures;
#define CHECK(x)                                                    \
    do {                                                            \
        if (!(x)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); \
            failures++;                                             \
        }                                                           \
    } while (0)

static cambot_health_t healthy(void) {
    cambot_health_t h;
    memset(&h, 0, sizeof h);
    snprintf(h.id, sizeof h.id, "cambot-c7e8");
    snprintf(h.name, sizeof h.name, "cambot-c7e8");
    snprintf(h.fw, sizeof h.fw, "0.3.0-12-gabc");
    h.uptime_s = 93784; /* 1d 2h 3m */
    h.have_rssi = true;
    h.rssi = -58;
    h.time_synced = true;
    snprintf(h.time_source, sizeof h.time_source, "ntp");
    h.sd_present = h.sd_ok = true;
    h.sd_free_mb = 20000;
    h.sd_total_mb = 30000;
    h.camera_ok = true;
    h.recording = true;
    h.fps = 4.93;
    h.face_mask = true;
    h.configured = true;
    h.indexing = true;
    h.hours_kept = 37;
    h.model_frames_today = 12;
    h.model_frames_cap = 500;
    h.heap_free = 50000;
    h.heap_min_free = 30000;
    h.psram_free = 4000000;
    return h;
}

static void status_and_problems(void) {
    cambot_health_t h = healthy();
    const char *p[CAMBOT_HEALTH_PROBLEM_MAX];
    CHECK(strcmp(cambot_health_status(&h), "ok") == 0);
    CHECK(cambot_health_problems(&h, p, CAMBOT_HEALTH_PROBLEM_MAX) == 0);
    h.rssi = -85;
    h.time_synced = false;
    CHECK(strcmp(cambot_health_status(&h), "degraded") == 0);
    CHECK(cambot_health_problems(&h, p, CAMBOT_HEALTH_PROBLEM_MAX) == 2);
    CHECK(strcmp(p[0], "wifi_weak") == 0 && strcmp(p[1], "time_not_synced") == 0);
    h = healthy();
    h.sd_present = h.sd_ok = false;
    h.recording = false;
    /* No card explains not recording: only no_sd is listed. */
    CHECK(cambot_health_problems(&h, p, CAMBOT_HEALTH_PROBLEM_MAX) == 1 && strcmp(p[0], "no_sd") == 0);
    h = healthy();
    h.configured = false;
    CHECK(strcmp(cambot_health_status(&h), "setup") == 0);
    CHECK(cambot_health_problems(&h, p, 0) == 0); /* respects cap */
}

static void json_public_and_detail(void) {
    cambot_health_t h = healthy();
    snprintf(h.last_model_error, sizeof h.last_model_error, "http_429");
    h.last_model_error_at = 1797000000;
    char pub[1024], det[1600];
    CHECK(cambot_health_json(&h, false, pub, sizeof pub) > 0);
    CHECK(cambot_health_json(&h, true, det, sizeof det) > 0);
    CHECK(strstr(pub, "\"status\":\"ok\"") && strstr(pub, "\"rssi\":-58") && strstr(pub, "\"fps\":4.9,"));
    CHECK(strstr(pub, "\"free_mb\":20000"));
    CHECK(strstr(pub, "\"time_synced\":true,\"time_source\":\"ntp\""));
    /* Detail fields stay out of the public body. */
    CHECK(!strstr(pub, "model") && !strstr(pub, "memory") && !strstr(pub, "indexing"));
    CHECK(strstr(det, "\"hours_kept\":37") && strstr(det, "\"last_error\":\"http_429\""));
    CHECK(strstr(det, "\"last_error_at\":1797000000") && strstr(det, "\"psram_free\":4000000"));
    h.have_rssi = false;
    h.hours_kept = -1;
    h.last_model_error[0] = '\0';
    CHECK(cambot_health_json(&h, true, det, sizeof det) > 0);
    CHECK(strstr(det, "\"rssi\":null") && strstr(det, "\"hours_kept\":null") && strstr(det, "\"last_error\":null"));
    CHECK(strstr(det, "\"wifi_down\""));
    CHECK(strstr(det, "\"keep_on\":false,\"alerts\":{\"sent\":0,\"failed\":0,\"last_sent\":null,\"last_failure\":null}"));
}

static cambot_health_alert_t alert(int64_t at, const char *noul, int status, int latency, const char *error) {
    cambot_health_alert_t a;
    memset(&a, 0, sizeof a);
    a.at = at;
    snprintf(a.noul, sizeof a.noul, "%s", noul);
    snprintf(a.when, sizeof a.when, "yes");
    a.http_status = status;
    a.latency_ms = latency;
    snprintf(a.error, sizeof a.error, "%s", error);
    return a;
}

/* The longest detail body fits the firmware's buffer (health_http.c, 1600). */
static void alerts_and_size(void) {
    cambot_health_t h = healthy();
    char det[1600];
    h.keep_on = true;
    h.alerts_sent = 4294967295u;
    h.alerts_failed = 4294967295u;
    h.last_alert = alert(1797273005, "hand", 200, 2450, "");
    h.last_alert_failure = alert(1797273100, "hand", 0, -1, "network");
    CHECK(cambot_health_json(&h, true, det, sizeof det) > 0);
    CHECK(strstr(det, "\"keep_on\":true"));
    CHECK(strstr(det, "\"last_sent\":{\"at\":1797273005,\"noul\":\"hand\",\"when\":\"yes\",\"status\":200,"
                      "\"latency_ms\":2450,\"error\":null}"));
    CHECK(strstr(det, "\"last_failure\":{\"at\":1797273100,\"noul\":\"hand\",\"when\":\"yes\",\"status\":null,"
                      "\"latency_ms\":null,\"error\":\"network\"}"));
    CHECK(!strstr(det, "https://"));
    char longest[48];
    memset(longest, 'n', sizeof longest - 1);
    longest[sizeof longest - 1] = '\0';
    snprintf(h.name, sizeof h.name, "%s", "\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"");
    snprintf(h.last_model_error, sizeof h.last_model_error, "%s", longest);
    h.last_model_error_at = 1797000000;
    h.last_alert = alert(1797273005, longest, 200, 2147483647, "");
    h.last_alert_failure = alert(1797273100, longest, 999, 2147483647, "network");
    h.uptime_s = 4294967295u;
    h.sd_free_mb = h.sd_total_mb = h.heap_free = h.heap_min_free = h.psram_free = 4294967295u;
    h.model_frames_today = h.model_frames_cap = 2147483647;
    h.hours_kept = 2147483647;
    h.have_rssi = false;
    h.time_synced = false;
    CHECK(cambot_health_json(&h, true, det, sizeof det) > 0);
}

static void escaping_and_overflow(void) {
    cambot_health_t h = healthy();
    snprintf(h.name, sizeof h.name, "a\"b\\c<i>\n");
    char out[4096];
    CHECK(cambot_health_json(&h, false, out, sizeof out) > 0);
    CHECK(strstr(out, "\"name\":\"a\\\"b\\\\c<i>\\u000a\""));
    CHECK(cambot_health_html(&h, out, sizeof out) > 0);
    CHECK(strstr(out, "a&quot;b\\c&lt;i&gt;") && !strstr(out, "<i>"));
    char small[40];
    CHECK(cambot_health_json(&h, true, small, sizeof small) == -1 && strcmp(small, "{}") == 0);
    CHECK(cambot_health_html(&h, small, sizeof small) == -1 && small[0] == '\0');
    CHECK(cambot_health_json(&h, true, small, 0) == -1);
}

static void html_next_step(void) {
    cambot_health_t h = healthy();
    char out[4096];
    int n = cambot_health_html(&h, out, sizeof out);
    CHECK(n > 0 && n < 3000); /* a few KB */
    CHECK(strstr(out, "Open the <b>cambot</b> app for live view."));
    CHECK(strstr(out, "1d 2h 3m") && strstr(out, "-58 dBm") && strstr(out, "on, 4.9 frames/s"));
    CHECK(!strstr(out, "<script") && !strstr(out, "<img"));
    CHECK(strstr(out, "set (NTP)"));
    snprintf(h.time_source, sizeof h.time_source, "companion");
    CHECK(cambot_health_html(&h, out, sizeof out) > 0 && strstr(out, "set (from the cambot app)"));
    h.time_synced = false;
    h.time_source[0] = '\0';
    CHECK(cambot_health_html(&h, out, sizeof out) > 0 && strstr(out, "not set yet"));
    CHECK(cambot_health_json(&h, false, out, sizeof out) > 0 && strstr(out, "\"time_source\":\"none\""));
    h = healthy();
    h.configured = false;
    CHECK(cambot_health_html(&h, out, sizeof out) > 0);
    CHECK(strstr(out, "Not set up yet") && strstr(out, "set it up"));
    CHECK(!strstr(out, "for live view"));
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "dump") == 0) {
        cambot_health_t h = healthy();
        char out[1600];
        cambot_health_json(&h, false, out, sizeof out);
        puts(out);
        snprintf(h.last_model_error, sizeof h.last_model_error, "timeout");
        h.last_model_error_at = 1797000000;
        h.keep_on = true;
        h.alerts_sent = 3;
        h.alerts_failed = 1;
        h.last_alert = alert(1797273005, "hand", 200, 2450, "");
        h.last_alert_failure = alert(1797273100, "hand", 404, 900, "http");
        cambot_health_json(&h, true, out, sizeof out);
        puts(out);
        h.keep_on = false;
        h.alerts_sent = h.alerts_failed = 0;
        memset(&h.last_alert, 0, sizeof h.last_alert);
        memset(&h.last_alert_failure, 0, sizeof h.last_alert_failure);
        h.have_rssi = false;
        h.hours_kept = -1;
        h.configured = false;
        h.time_synced = false;
        h.time_source[0] = '\0';
        h.last_model_error[0] = '\0';
        cambot_health_json(&h, true, out, sizeof out);
        puts(out);
        return 0;
    }
    status_and_problems();
    json_public_and_detail();
    escaping_and_overflow();
    html_next_step();
    alerts_and_size();
    if (failures) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    puts("health: ok");
    return 0;
}
