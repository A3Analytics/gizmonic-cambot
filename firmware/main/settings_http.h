#pragma once

/* The companion's Settings page (P-1) and model keys (P-2):
 *   GET/POST /api/v1/settings     name, time zone, scene, orientation, face
 *                                 masking and indexing, read and changed together
 *   GET /api/v1/keys              which model keys are set (never the values)
 *   PUT/DELETE /api/v1/keys/{name}
 *   GET /api/v1/timezones         the IANA zones the camera knows
 * Validation is in components/config (host tested). Every route needs a token. */

#include <stdbool.h>

#include "cambot_config.h"
#include "esp_http_server.h"

typedef struct {
    cambot_config_t *config;           /* the live settings; changed only on the HTTP task */
    const char *camera_id;
    const char *face_model_active;     /* the model loaded at boot */
    bool (*authorized)(httpd_req_t *req);
    bool (*apply_orientation)(const char *name);
} cambot_settings_ops_t;

void cambot_settings_http_register(httpd_handle_t server, const cambot_settings_ops_t *ops);

/* Hand the indexing settings and keys in cfg to the indexer. Call at boot and
 * after any change. */
void cambot_settings_apply_indexing(const cambot_config_t *cfg);
