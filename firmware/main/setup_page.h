#pragma once

/* One-time setup link. After Improv puts the camera on Wi-Fi it returns
 * http://<ip>/setup#code=<code>. The code proves the person opening the page
 * is the one at the USB cable: it lets them set the camera password once,
 * then stops working. A new link replaces the old one. Codes last 30 minutes
 * and are cancelled after 5 wrong tries. */

#include <stdbool.h>
#include <stddef.h>

#include "cambot_config.h"
#include "esp_http_server.h"

void cambot_setup_init(cambot_config_t *config, const char *camera_id);

/* Make a new code and write the link for this IP address into url. */
bool cambot_setup_new_url(const char *ip, char *url, size_t cap);

/* GET /setup and POST /api/v1/setup. Neither needs the camera password. */
void cambot_setup_register(httpd_handle_t server);
