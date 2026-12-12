#pragma once

/* Improv Wi-Fi over the USB serial port (the UART0 console). ESP-IDF only.
 * The protocol logic is in cambot_improv.h and is host tested. */

#include <stdbool.h>
#include <stddef.h>

#include "cambot_improv.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    /* READY when there is no working Wi-Fi, PROVISIONED when on Wi-Fi. */
    improv_state_t (*state)(void);
    /* Try the network; block until it joins or fails. On success the settings
     * are saved and url holds the page to open next. */
    bool (*connect)(const char *ssid, const char *password, char *url, size_t cap);
    /* The page to open when already on Wi-Fi; false if there is none. */
    bool (*url)(char *url, size_t cap);
    /* Firmware name, version, chip and device name. */
    void (*info)(const char *out[4]);
    /* Scan and call emit for each network, strongest first. */
    void (*scan)(void (*emit)(const char *ssid, int rssi, bool secured));
} cambot_improv_ops_t;

/* Takes over reading UART0 and answers Improv packets on it. Log output keeps
 * going to the same port. */
void cambot_improv_serial_start(const cambot_improv_ops_t *ops);

#ifdef __cplusplus
}
#endif
