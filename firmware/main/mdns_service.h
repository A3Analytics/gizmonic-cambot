#pragma once

#include <stdbool.h>

/* Call after esp_netif_init(). The mDNS component follows the Wi-Fi station
 * interface on its own, so this may run before Wi-Fi joins. */
bool cambot_mdns_start(const char *id, const char *fw, bool configured);

/* Update the "configured" TXT key, for when the API token is set or cleared
 * while running. */
void cambot_mdns_set_configured(bool configured);
