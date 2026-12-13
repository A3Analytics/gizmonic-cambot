#pragma once

/* Login and API tokens on the camera (P-3, X-1 to X-4): the hashed admin
 * password and token table in NVS (namespace "auth"), the Bearer check every
 * protected route uses, the BOOT button, and the /api/v1/tokens routes. */

#include <stdbool.h>
#include <stdint.h>

#include "cambot_auth.h"
#include "cambot_config.h"
#include "esp_http_server.h"

/* Loads the table, and moves a plain password left in cfg->api_token by
 * older firmware (or seeded from secrets.h) into the hashed form, clearing
 * the plain copy. Call after the config is loaded, before the server starts. */
void cambot_auth_start(cambot_config_t *cfg);

bool cambot_auth_configured(void);

/* True for a valid token, or (for clients from before tokens) the admin
 * password itself, which is rate limited like a login. */
bool cambot_auth_authorized(httpd_req_t *req);

/* BOOT was pressed in the last two minutes. */
bool cambot_auth_boot_recent(void);

/* Forgets the BOOT press once setup used it. */
void cambot_auth_boot_consume(void);

/* Sets the admin password and revokes every token. With a token_name, also
 * creates a first token into token (CAMBOT_AUTH_TOKEN_CAP bytes). */
cambot_auth_err_t cambot_auth_setup(const char *password, const char *token_name, char *token, uint32_t *id,
                                    uint32_t *created);

/* Rate limit shared by login, setup and the password-as-Bearer path:
 * milliseconds to wait, 0 to go ahead. */
int64_t cambot_auth_limit_wait(void);
void cambot_auth_limit_fail(void);

/* Sends 429 with Retry-After. */
esp_err_t cambot_auth_send_limited(httpd_req_t *req, int64_t wait_ms);

/* Reads a JSON body of at most cap - 1 bytes into buf; false if missing or too big. */
bool cambot_auth_read_body(httpd_req_t *req, char *buf, size_t cap);

void cambot_auth_register(httpd_handle_t server);
