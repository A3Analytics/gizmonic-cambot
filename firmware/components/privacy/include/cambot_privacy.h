#pragma once

/* Face masking for frames that leave the device (milestone M6a, egress stage).
 *
 * Every outbound JPEG goes through cambot_privacy_filter(). Detection and
 * re-encoding run in a "privacy" worker task on core 1 at a priority below
 * the recorder, so the recorder preempts it and never waits on it. Callers
 * must not hold camera_lock or the preview lock while they call this.
 *
 * Fail closed: if the detector is not ready or fails, the whole frame is
 * masked. If masking fails or the worker does not answer within
 * CONFIG_CAMBOT_PRIVACY_TIMEOUT_MS, the call returns an error and the caller
 * sends nothing. With the build flag off, frames pass unchanged. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "esp_http_server.h"

typedef enum {
    CAMBOT_PRIVACY_PASS = 0, /* masking off (build flag or setting): not masked */
    CAMBOT_PRIVACY_CLEAR,    /* detector ran and found no face: not masked */
    CAMBOT_PRIVACY_MASKED,   /* faces found and masked, re-encoded */
    CAMBOT_PRIVACY_WHOLE,    /* no usable detector result: whole frame masked */
} cambot_privacy_outcome_t;

typedef struct {
    const uint8_t *jpeg; /* send these bytes; may point at the caller's input */
    size_t len;
    cambot_privacy_outcome_t outcome;
    uint8_t faces;
    void *owned; /* internal; released by cambot_privacy_done() */
} cambot_privacy_frame_t;

/* Starts the worker and loads the model in the background. Safe to call more
 * than once; cambot_privacy_filter() also starts it on first use. */
void cambot_privacy_start(void);

/* Wait up to timeout_ms for the model to finish loading (or fail). Returns
 * true when the detector is ready. Call at boot before Wi-Fi and the recorder
 * start, so the load has internal RAM to itself. */
bool cambot_privacy_wait_ready(uint32_t timeout_ms);

/* ESP_OK: send out->len bytes at out->jpeg, then call cambot_privacy_done().
 * The input must stay valid until then, because out->jpeg may point into it.
 * Any other result: send nothing. Never call from the recorder task. */
esp_err_t cambot_privacy_filter(const uint8_t *jpeg, size_t len, cambot_privacy_frame_t *out);

/* The same without the turn below, for a picture that did not come straight
 * from the sensor or the recordings and is already the right way up. */
esp_err_t cambot_privacy_filter_upright(const uint8_t *jpeg, size_t len, cambot_privacy_frame_t *out);

void cambot_privacy_done(cambot_privacy_frame_t *frame);

/* Clockwise degrees (0, 90, 180 or 270) by which every frame from the sensor
 * or the recordings is turned on its way out, for a camera mounted on its
 * side: the sensor can flip and mirror but not turn by 90. Recordings stay as
 * the sensor wrote them. A turned frame is decoded and encoded again, in the
 * worker, even with masking off. */
void cambot_privacy_set_turn(int degrees);
int cambot_privacy_turn(void);

const char *cambot_privacy_outcome_name(cambot_privacy_outcome_t outcome);

/* Writes a JSON object such as {"enabled":true,"detector":"ready",...}.
 * Returns the length written, or -1 if it does not fit. */
int cambot_privacy_status_json(char *dst, size_t cap);

/* Before cambot_privacy_start(): model "fast" or "accurate" (setting
 * face_model; a model not built in keeps the build default) and whether
 * masking starts on (setting face_mask). */
void cambot_privacy_configure(const char *model, bool enabled);

/* Turn masking on or off while running. Off: frames leave unchanged, with
 * X-Cambot-Privacy: off, and the detector does no work. The model stays
 * loaded, so turning it back on takes effect with the next frame. */
void cambot_privacy_set_enabled(bool enabled);
bool cambot_privacy_enabled(void);

/* LAN helpers: filter, set X-Cambot-Privacy, and send. On failure they send
 * 503 (whole response) or skip the frame (chunk) and never send it clear. */
esp_err_t cambot_privacy_httpd_send_jpeg(httpd_req_t *req, const uint8_t *jpeg, size_t len);
esp_err_t cambot_privacy_httpd_send_chunk(httpd_req_t *req, const uint8_t *jpeg, size_t len);

/* Live view (requirement P-5): send the masked copy of recorder frame `seq`,
 * shared by every caller (see cambot_live_frame.h and privacy_live.c). The
 * input only needs to stay valid during the call: a request that waits for a
 * face search is finished later by the "live" task. Same fail-closed rules
 * and X-Cambot-Privacy values as cambot_privacy_httpd_send_jpeg(), plus
 * X-Cambot-Live (hit, join, fill or off) and X-Cambot-Frame (the sequence). */
esp_err_t cambot_privacy_httpd_send_live(httpd_req_t *req, const uint8_t *jpeg, size_t len, uint32_t seq);

/* {"requests":..,"searches":..,"hits":..,"joins":..,"failures":..,"bypassed":..,"frame":..}.
 * Returns the length written, or -1 if it does not fit. */
int cambot_privacy_live_json(char *dst, size_t cap);
