/* mDNS (requirement S-9): answer at cambot-XXXX.local and advertise
 * _cambot._tcp on port 80, so the companion app can list the camera.
 * TXT keys, read by companion/src/cambot/discovery.py:
 *   id          camera id, as /api/v1/ping returns it
 *   fw          firmware version, as /api/v1/ping returns it
 *   configured  "1" when an API token is set, else "0"
 *
 * The station also gets an IPv6 link-local address. Without one the camera
 * cannot answer AAAA queries for cambot-XXXX.local, and resolvers that ask
 * for both A and AAAA (curl, Python, browsers on macOS) wait about 5 s for
 * the AAAA answer before each new connection.
 */

#include "mdns_service.h"

#include <stdio.h>

#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "mdns.h"

static bool started;

static void add_ip6_linklocal(void) {
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (sta) {
        esp_netif_create_ip6_linklocal(sta);
    }
}

static void on_connected(void *arg, esp_event_base_t base, int32_t id, void *data) {
    (void)arg;
    (void)base;
    (void)id;
    (void)data;
    add_ip6_linklocal();
}

bool cambot_mdns_start(const char *id, const char *fw, bool configured) {
    esp_err_t err = mdns_init();
    if (err != ESP_OK) {
        printf("mdns=fail err=%s\n", esp_err_to_name(err));
        return false;
    }
    mdns_hostname_set(id);
    mdns_instance_name_set(id);
    mdns_txt_item_t txt[] = {
        {"id", id},
        {"fw", fw},
        {"configured", configured ? "1" : "0"},
    };
    err = mdns_service_add(id, "_cambot", "_tcp", 80, txt, sizeof txt / sizeof txt[0]);
    if (err != ESP_OK) {
        printf("mdns=fail err=%s\n", esp_err_to_name(err));
        mdns_free();
        return false;
    }
    started = true;
    esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_CONNECTED, &on_connected, NULL);
    add_ip6_linklocal(); /* in case Wi-Fi joined already; fails harmlessly if not */
    printf("mdns=ok host=%s.local service=_cambot._tcp configured=%d\n", id, configured ? 1 : 0);
    return true;
}

void cambot_mdns_set_configured(bool configured) {
    if (started) {
        mdns_service_txt_item_set("_cambot", "_tcp", "configured", configured ? "1" : "0");
    }
}
