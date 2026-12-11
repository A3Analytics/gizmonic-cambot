#include "cambot_improv_serial.h"

#include <stdio.h>
#include <string.h>

#include "driver/uart.h"
#include "driver/uart_vfs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define PORT UART_NUM_0

static const cambot_improv_ops_t *ops;

/* One uart_write_bytes call per packet: the driver holds its transmit lock
 * for the whole call, so log lines from other tasks cannot split a packet. */
static void send(const uint8_t *pkt, size_t n) {
    if (n) {
        uart_write_bytes(PORT, pkt, n);
    }
}

static void send_state(improv_state_t state) {
    uint8_t pkt[IMPROV_MAX_PACKET];
    uint8_t b = (uint8_t)state;
    send(pkt, improv_build(IMPROV_TYPE_CURRENT_STATE, &b, 1, pkt, sizeof pkt));
}

static void send_error(improv_error_t err) {
    uint8_t pkt[IMPROV_MAX_PACKET];
    uint8_t b = (uint8_t)err;
    send(pkt, improv_build(IMPROV_TYPE_ERROR_STATE, &b, 1, pkt, sizeof pkt));
}

static void send_result(uint8_t cmd, const char *const *strings, size_t count) {
    uint8_t pkt[IMPROV_MAX_PACKET];
    send(pkt, improv_build_result(cmd, strings, count, pkt, sizeof pkt));
}

static void emit_network(const char *ssid, int rssi, bool secured) {
    char level[8];
    snprintf(level, sizeof level, "%d", rssi);
    const char *row[3] = {ssid, level, secured ? "YES" : "NO"};
    send_result(IMPROV_CMD_GET_WIFI_NETWORKS, row, 3);
}

static void send_url(uint8_t cmd) {
    char url[128];
    if (ops->url(url, sizeof url)) {
        const char *one[1] = {url};
        send_result(cmd, one, 1);
    } else {
        send_result(cmd, NULL, 0);
    }
}

static void handle(const improv_packet_t *p) {
    uint8_t cmd, len;
    const uint8_t *payload;
    if (!improv_rpc_split(p, &cmd, &payload, &len)) {
        send_error(IMPROV_ERROR_INVALID_RPC);
        return;
    }
    switch (cmd) {
    case IMPROV_CMD_WIFI_SETTINGS: {
        char ssid[33], password[65], url[128];
        if (!improv_parse_wifi(payload, len, ssid, sizeof ssid, password, sizeof password)) {
            send_error(IMPROV_ERROR_INVALID_RPC);
            return;
        }
        send_error(IMPROV_ERROR_NONE);
        send_state(IMPROV_STATE_PROVISIONING);
        bool ok = ops->connect(ssid, password, url, sizeof url);
        memset(password, 0, sizeof password);
        if (ok) {
            send_state(IMPROV_STATE_PROVISIONED);
            const char *one[1] = {url};
            send_result(IMPROV_CMD_WIFI_SETTINGS, one, 1);
        } else {
            send_error(IMPROV_ERROR_UNABLE_TO_CONNECT);
            send_state(ops->state());
        }
        return;
    }
    case IMPROV_CMD_GET_CURRENT_STATE: {
        improv_state_t state = ops->state();
        send_state(state);
        if (state == IMPROV_STATE_PROVISIONED) {
            send_url(IMPROV_CMD_GET_CURRENT_STATE);
        }
        return;
    }
    case IMPROV_CMD_GET_DEVICE_INFO: {
        const char *info[4];
        ops->info(info);
        send_result(IMPROV_CMD_GET_DEVICE_INFO, info, 4);
        return;
    }
    case IMPROV_CMD_GET_WIFI_NETWORKS:
        ops->scan(emit_network);
        send_result(IMPROV_CMD_GET_WIFI_NETWORKS, NULL, 0);
        return;
    default:
        send_error(IMPROV_ERROR_UNKNOWN_RPC);
        return;
    }
}

static void improv_task(void *arg) {
    static improv_reader_t reader;
    improv_reader_init(&reader);
    uint8_t chunk[64];
    while (1) {
        int n = uart_read_bytes(PORT, chunk, sizeof chunk, pdMS_TO_TICKS(100));
        for (int i = 0; i < n; i++) {
            improv_packet_t p;
            improv_feed_t f = improv_reader_feed(&reader, chunk[i], &p);
            if (f == IMPROV_FEED_PACKET && p.type == IMPROV_TYPE_RPC) {
                handle(&p);
            } else if (f == IMPROV_FEED_BAD_PACKET) {
                send_error(IMPROV_ERROR_INVALID_RPC);
            }
        }
    }
}

void cambot_improv_serial_start(const cambot_improv_ops_t *o) {
    ops = o;
    /* The console already set the baud rate; the driver adds a receive
     * buffer, and routing stdout through it keeps log writes and packet
     * writes from interleaving byte by byte. */
    esp_err_t err = uart_driver_install(PORT, 1024, 0, 0, NULL, 0);
    if (err != ESP_OK) {
        printf("improv=fail err=%d\n", (int)err);
        return;
    }
    uart_vfs_dev_use_driver(PORT);
    xTaskCreate(improv_task, "improv", 6144, NULL, 4, NULL);
    printf("improv=serial\n");
}
