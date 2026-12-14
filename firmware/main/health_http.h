#pragma once

#include <stdbool.h>

#include "cambot_config.h"
#include "esp_http_server.h"

/* GET / (HTML) and GET /health (JSON) without a password, and GET
 * /api/v1/health and POST /api/v1/time with one (requirements T-3, P-4). The facts are gathered here and
 * rendered by components/health. */
void cambot_health_http_register(httpd_handle_t server, const char *camera_id, const cambot_config_t *config,
                                 bool (*authorized)(httpd_req_t *req));
