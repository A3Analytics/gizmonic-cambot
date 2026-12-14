#include "setup_page.h"

#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "auth_http.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "mdns_service.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#define CODE_LEN 12
#define CODE_TTL_US (30LL * 60 * 1000000)
#define MAX_TRIES 5

static cambot_config_t *config;
static const char *camera_id;
static SemaphoreHandle_t lock;
static char code[CODE_LEN + 1];
static int64_t code_expires;
static int tries_left;

void cambot_setup_init(cambot_config_t *cfg, const char *id) {
    config = cfg;
    camera_id = id;
    lock = xSemaphoreCreateMutex();
}

bool cambot_setup_new_url(const char *ip, char *url, size_t cap) {
    /* 32 symbols without 0/O or 1/I: 60 bits, easy to read back if typed. */
    static const char alphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    xSemaphoreTake(lock, portMAX_DELAY);
    for (int i = 0; i < CODE_LEN; i++) {
        code[i] = alphabet[esp_random() & 31];
    }
    code[CODE_LEN] = '\0';
    code_expires = esp_timer_get_time() + CODE_TTL_US;
    tries_left = MAX_TRIES;
    int n = snprintf(url, cap, "http://%s/setup#code=%s", ip, code);
    xSemaphoreGive(lock);
    printf("setup=link_ready\n");
    return n > 0 && (size_t)n < cap;
}

/* Constant time, so the time taken does not reveal how many characters match. */
static bool code_matches(const char *got) {
    if (strlen(got) != CODE_LEN) {
        return false;
    }
    unsigned diff = 0;
    for (int i = 0; i < CODE_LEN; i++) {
        diff |= (unsigned)(got[i] ^ code[i]);
    }
    return diff == 0;
}

static esp_err_t reply(httpd_req_t *req, const char *status, const char *body) {
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, body);
}

/* POST /api/v1/setup {"code"?, "password", "token_name"?}: the setup code,
 * or a BOOT press in the last two minutes without a code, sets the admin
 * password (P-3). Every token is revoked; with token_name a first token is
 * made and returned once. Once a password is saved only the BOOT press (the
 * recovery path, which needs a hand on the camera) may replace it; a code
 * gets 409, so a leaked or replayed code cannot take over a working camera
 * and revoke its clients' tokens. */
static esp_err_t setup_post(httpd_req_t *req) {
    char body[256];
    if (!cambot_auth_read_body(req, body, sizeof body)) {
        return reply(req, "400 Bad Request", "{\"error\":\"body\"}");
    }
    cJSON *json = cJSON_Parse(body);
    memset(body, 0, sizeof body);
    const cJSON *c = cJSON_GetObjectItem(json, "code");
    const cJSON *p = cJSON_GetObjectItem(json, "password");
    const cJSON *n = cJSON_GetObjectItem(json, "token_name");
    if ((c && !cJSON_IsString(c)) || !cJSON_IsString(p) || (n && !cJSON_IsString(n))) {
        cJSON_Delete(json);
        return reply(req, "400 Bad Request", "{\"error\":\"body\"}");
    }

    if (c && cambot_auth_configured()) {
        cJSON_Delete(json);
        printf("setup=refused reason=configured via=code\n");
        return reply(req, "409 Conflict", "{\"error\":\"configured\"}");
    }

    xSemaphoreTake(lock, portMAX_DELAY);
    bool match;
    if (c) {
        bool live = code[0] && esp_timer_get_time() < code_expires && tries_left > 0;
        match = live && code_matches(c->valuestring);
        if (live && !match && --tries_left == 0) {
            code[0] = '\0';
            printf("setup=code_cancelled (too many wrong tries)\n");
        }
    } else {
        match = cambot_auth_boot_recent();
    }
    if (!match) {
        xSemaphoreGive(lock);
        cJSON_Delete(json);
        return reply(req, "403 Forbidden", c ? "{\"error\":\"code\"}" : "{\"error\":\"boot\"}");
    }

    char token[CAMBOT_AUTH_TOKEN_CAP] = "";
    uint32_t token_id = 0, created = 0;
    cambot_auth_err_t err = cambot_auth_setup(p->valuestring, n ? n->valuestring : NULL, token, &token_id, &created);
    if (err == CAMBOT_AUTH_OK) {
        if (c) {
            code[0] = '\0'; /* used */
        } else {
            cambot_auth_boot_consume();
        }
    }
    xSemaphoreGive(lock);
    memset(p->valuestring, 0, strlen(p->valuestring));
    cJSON_Delete(json);
    if (err == CAMBOT_AUTH_BAD_NAME) {
        return reply(req, "400 Bad Request", "{\"error\":\"name\"}");
    }
    if (err == CAMBOT_AUTH_FAILED) {
        return reply(req, "500 Internal Server Error", "{\"error\":\"store\"}");
    }
    if (err != CAMBOT_AUTH_OK) {
        return reply(req, "400 Bad Request", "{\"error\":\"password\"}");
    }
    printf("setup=password_set via=%s\n", c ? "code" : "boot");
    char out[192];
    if (token[0]) {
        char when[16];
        snprintf(when, sizeof when, created ? "%u" : "null", (unsigned)created);
        snprintf(out, sizeof out,
                 "{\"ok\":true,\"id\":\"%s\",\"token\":\"%s\",\"token_id\":%u,\"created\":%s}", camera_id,
                 token, (unsigned)token_id, when);
    } else {
        snprintf(out, sizeof out, "{\"ok\":true,\"id\":\"%s\"}", camera_id);
    }
    esp_err_t sent = reply(req, "200 OK", out);
    memset(out, 0, sizeof out);
    memset(token, 0, sizeof token);
    return sent;
}

static const char PAGE[] =
    "<!DOCTYPE html><html lang=en><head><meta charset=utf-8>"
    "<meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>Set up your Cambot</title><style>"
    "body{font:16px/1.5 system-ui,sans-serif;max-width:28rem;margin:3rem auto;padding:0 1rem;color:#222}"
    "h1{font-size:1.4rem}label{display:block;margin:.8rem 0 .2rem}"
    "input{width:100%;box-sizing:border-box;padding:.5rem;font-size:1rem}"
    "button{margin-top:1rem;padding:.6rem 1.2rem;font-size:1rem}"
    ".err{color:#b00020}.ok{color:#11632f}.muted{color:#666;font-size:.9rem}"
    "</style></head><body><h1>Set up <span id=name>your Cambot</span></h1>"
    "<div id=form><p>Choose a password for this camera. You will use it to sign in "
    "to the camera and to connect tools to it.</p>"
    "<label for=p1>Camera password</label><input id=p1 type=password autocomplete=new-password>"
    "<label for=p2>Type it again</label><input id=p2 type=password autocomplete=new-password>"
    "<p class=muted>10 to 64 characters, no spaces. Save it in your password manager.</p>"
    "<button id=go>Save password</button><p id=msg role=status></p></div>"
    "<script>"
    "const code=new URLSearchParams(location.hash.slice(1)).get('code');"
    "history.replaceState(null,'',location.pathname);"
    "const msg=document.getElementById('msg');"
    "fetch('/api/v1/ping').then(r=>r.json()).then(j=>{document.getElementById('name').textContent=j.id}).catch(()=>{});"
    "if(!code){document.getElementById('form').innerHTML='<p class=err>This page needs the one-time link "
    "from the setup page. Run Wi-Fi setup again to get a new link.</p>'}"
    "document.getElementById('go').onclick=async()=>{"
    "const a=document.getElementById('p1').value,b=document.getElementById('p2').value;"
    "msg.className='err';"
    "if(a.length<10||a.length>64||/\\s/.test(a)){msg.textContent='Use 10 to 64 characters and no spaces.';return}"
    "if(a!==b){msg.textContent='The two passwords do not match.';return}"
    "msg.className='';msg.textContent='Saving\\u2026';"
    "try{const r=await fetch('/api/v1/setup',{method:'POST',headers:{'Content-Type':'application/json'},"
    "body:JSON.stringify({code,password:a})});"
    "if(r.ok){document.getElementById('form').innerHTML='<p class=ok>Password saved. Your camera is set up "
    "and recording.</p>';return}"
    "const j=await r.json().catch(()=>({}));msg.className='err';"
    "msg.textContent=j.error==='code'?'This link has expired or was already used. Run Wi-Fi setup again "
    "to get a new link.':'The camera did not accept that password. Use 10 to 64 characters, no spaces.'"
    "}catch(e){msg.className='err';msg.textContent='Could not reach the camera. Check that this computer "
    "is on the same network.'}};"
    "</script></body></html>";

static esp_err_t setup_get(httpd_req_t *req) {
    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Referrer-Policy", "no-referrer");
    return httpd_resp_send(req, PAGE, sizeof PAGE - 1);
}

void cambot_setup_register(httpd_handle_t server) {
    httpd_uri_t get = {.uri = "/setup", .method = HTTP_GET, .handler = setup_get};
    httpd_uri_t post = {.uri = "/api/v1/setup", .method = HTTP_POST, .handler = setup_post};
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &get));
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &post));
}
