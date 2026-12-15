#pragma once

/* Slow API requests run off the HTTP task, and the live view gives way to
 * them.
 *
 * esp_http_server runs every handler on its one task. A recorded frame or a
 * clip scans the SD index there, a noul test waits up to 45 s for a model, and
 * meanwhile every other request waits, so the live view froze with no
 * explanation. A route registered here instead runs on the "httpwork" task,
 * one request at a time, in arrival order, and the HTTP task stays free.
 * While such a request is queued or running, the live-frame handler calls
 * cambot_work_preempt_live(), which answers "paused" instead of letting the
 * live view search for faces and send a JPEG.
 *
 * When the worker's queue is full the request runs on the HTTP task, still
 * one slow request at a time, as before this change. */

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"
#include "esp_http_server.h"

/* Register a slow route. label names it in the paused reply: [a-z_] only.
 * The handler runs unchanged; it sees the same request, with uri->user_ctx. */
esp_err_t cambot_work_register(httpd_handle_t server, const httpd_uri_t *uri, const char *label);

/* For the live-frame handler: if a slow request is in progress, send the
 * paused reply (503, X-Cambot-Live: paused) and return true. */
bool cambot_work_preempt_live(httpd_req_t *req);

/* {"active":n,"handled":n,"preempted":n,"overflow":n} for status. Returns the
 * length, or -1 if cap is too small. */
int cambot_work_json(char *dst, size_t cap);
