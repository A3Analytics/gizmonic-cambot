#include "cambot_alert.h"
#include "cambot_llm.h"

#include <stdio.h>
#include <string.h>

static int require(int cond, const char *message) {
    if (!cond) {
        fprintf(stderr, "fail %s\n", message);
        return 1;
    }
    return 0;
}

int main(void) {
    char body[1024];
    int length;
    int failed = 0;

    length = cambot_openai_body(body, sizeof body, "gpt-4.1-mini", "say \"hi\"", "qqo=", 128);
    failed |= require(length > 0, "openai length");
    failed |= require(strstr(body, "gpt-4.1-mini") != NULL, "openai model");
    failed |= require(strstr(body, "image_url") != NULL, "openai image");
    failed |= require(strstr(body, "data:image/jpeg;base64,qqo=") != NULL, "openai b64");
    failed |= require(strstr(body, "say \\\"hi\\\"") != NULL, "openai escape");

    length = cambot_anthropic_body(body, sizeof body, "claude-sonnet-4-5", "look", "qqo=", 64);
    failed |= require(length > 0, "anthropic length");
    failed |= require(strstr(body, "\"media_type\":\"image/jpeg\"") != NULL, "anthropic media");
    failed |= require(strstr(body, "base64") != NULL, "anthropic source");

    length = cambot_jev_body(body, sizeof body, CAMBOT_JEV_MODEL, "present", "Is it there?", "qqo=");
    failed |= require(length > 0, "jev length");
    failed |= require(strstr(body, CAMBOT_JEV_MODEL) != NULL, "jev model");
    failed |= require(strstr(body, "\"type\":\"noul\"") != NULL, "jev noul");
    failed |= require(strstr(body, "img1") != NULL, "jev asset");
    failed |= require(strstr(CAMBOT_JEV_IMAGES_HEADER, "TypeSafe-Danger-Zone-Images") != NULL, "header");

    {
        cambot_jev_asset assets[] = {{"ex_00", "qqo="}, {"ex_01", "qqo="}};
        cambot_jev_question questions[] = {
            {"tip", "Is the tip bent in `photo`? A yes looks like ex_00. A no looks like ex_01.", 1,
             "the pipette tip in `photo`"},
            {"attached", "Is a tip attached in `photo`?", 0, NULL},
        };
        char request[2048];
        int previous = 0;
        length = cambot_jev_request(request, sizeof request, CAMBOT_JEV_MODEL, "qqo=", assets, 2, questions, 2);
        failed |= require(length > 0, "jev request length");
        failed |= require(strstr(request, "\"ex_00\"") != NULL, "example asset");
        failed |= require(strstr(request, "A yes looks like ex_00") != NULL, "example text");
        failed |= require(strstr(request, "\"type\":\"box\"") != NULL, "box question");
        failed |= require(strstr(request, "tip__box") != NULL, "box name");
        failed |= require(strstr(request, "\"attached\"") != NULL, "second noul");
        failed |= require(request[length - 1] == '}', "request closed");
        {
            int braces = 0;
            int quotes = 0;
            int escaped = 0;
            for (int i = 0; i < length; i++) {
                if (escaped) {
                    escaped = 0;
                    continue;
                }
                if (request[i] == '\\') {
                    escaped = 1;
                    continue;
                }
                if (request[i] == '"') {
                    quotes++;
                    continue;
                }
                if (quotes % 2) {
                    continue;
                }
                if (request[i] == '{') {
                    braces++;
                }
                if (request[i] == '}') {
                    braces--;
                }
            }
            failed |= require(braces == 0, "braces balance");
            failed |= require(quotes % 2 == 0, "quotes balance");
        }
        failed |= require(cambot_alert_edge(&previous, 0.91, 1) == 1, "first yes sends");
        failed |= require(previous == 1, "yes latched");
        failed |= require(cambot_alert_edge(&previous, 0.8, 1) == 0, "following yes stays quiet");
        failed |= require(cambot_alert_edge(&previous, 0.1, 1) == 0, "no clears the latch");
        failed |= require(previous == 0, "latch cleared");
        failed |= require(cambot_alert_edge(&previous, 0.7, 1) == 1, "yes after no sends");
    }
    {
        cambot_alert_log_t log;
        cambot_alert_event_t event;
        memset(&log, 0, sizeof log);
        cambot_alert_event(&event, 1797273005, "hand", true, 0.93, true, 200, 2450);
        cambot_alert_log_note(&log, &event);
        failed |= require(log.sent == 1 && log.failed == 0, "a sent alert is counted");
        failed |= require(strcmp(log.last_sent.noul, "hand") == 0 && strcmp(log.last_sent.when, "yes") == 0,
                          "last sent keeps the noul and side");
        failed |= require(log.last_sent.http_status == 200 && log.last_sent.latency_ms == 2450 &&
                              log.last_sent.error[0] == '\0',
                          "last sent keeps status and latency");
        cambot_alert_event(&event, 1797273100, "hand", false, 0.2, false, 404, -5);
        cambot_alert_log_note(&log, &event);
        failed |= require(log.failed == 1 && strcmp(log.last_failure.error, "http") == 0, "a 404 is an http failure");
        failed |= require(log.last_failure.latency_ms == -1 && strcmp(log.last_failure.when, "no") == 0,
                          "unknown latency is -1");
        failed |= require(log.last_sent.at == 1797273005, "a failure keeps the last sent");
        cambot_alert_event(&event, 1797273200, "a_very_long_noul_name_that_goes_on_and_on_past_the_end_of_it", true,
                           0.9, false, 0, 100);
        cambot_alert_log_note(&log, &event);
        failed |= require(strcmp(log.last_failure.error, "network") == 0 && log.last_failure.http_status == 0,
                          "no reply is a network failure");
        failed |= require(strlen(log.last_failure.noul) == sizeof log.last_failure.noul - 1, "long names are cut");
        failed |= require(log.failed == 2 && log.sent == 1, "counts add up");
    }
    failed |= require(strcmp(cambot_llm_failure_reason(0), "network") == 0, "no reply is network");
    failed |= require(strcmp(cambot_llm_failure_reason(401), "key") == 0, "401 is the key");
    failed |= require(strcmp(cambot_llm_failure_reason(403), "key") == 0, "403 is the key");
    failed |= require(strcmp(cambot_llm_failure_reason(402), "credit") == 0, "402 is credit");
    failed |= require(strcmp(cambot_llm_failure_reason(429), "limit") == 0, "429 is a limit");
    failed |= require(strcmp(cambot_llm_failure_reason(404), "not_found") == 0, "404 is not found");
    failed |= require(strcmp(cambot_llm_failure_reason(503), "server") == 0, "5xx is the server");
    failed |= require(strcmp(cambot_llm_failure_reason(400), "request") == 0, "other 4xx is the request");
    failed |= require(strcmp(cambot_llm_failure_reason(200), "reply") == 0, "a bad 2xx is the reply");
    return failed;
}
