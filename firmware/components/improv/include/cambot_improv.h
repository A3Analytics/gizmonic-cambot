#pragma once

/* Improv Wi-Fi serial protocol (https://www.improv-wifi.com/serial/), version 1.
 *
 * Packet: "IMPROV", version, type, length, data[length], checksum, where the
 * checksum is the low byte of the sum of every byte before it. Packets from
 * the camera are followed by '\n' so they sit on their own line among the
 * log output that shares the serial port.
 *
 * This file is plain C with no ESP-IDF dependency and is host tested.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define IMPROV_VERSION 1
#define IMPROV_MAX_DATA 255
/* Header (6) + version + type + length + data + checksum + newline. */
#define IMPROV_MAX_PACKET (6 + 3 + IMPROV_MAX_DATA + 2)

typedef enum {
    IMPROV_TYPE_CURRENT_STATE = 0x01,
    IMPROV_TYPE_ERROR_STATE = 0x02,
    IMPROV_TYPE_RPC = 0x03,
    IMPROV_TYPE_RPC_RESULT = 0x04,
} improv_type_t;

typedef enum {
    IMPROV_STATE_READY = 0x02,        /* authorized, waiting for Wi-Fi details */
    IMPROV_STATE_PROVISIONING = 0x03, /* trying the Wi-Fi details it was sent */
    IMPROV_STATE_PROVISIONED = 0x04,  /* on Wi-Fi */
} improv_state_t;

typedef enum {
    IMPROV_ERROR_NONE = 0x00,
    IMPROV_ERROR_INVALID_RPC = 0x01,
    IMPROV_ERROR_UNKNOWN_RPC = 0x02,
    IMPROV_ERROR_UNABLE_TO_CONNECT = 0x03,
    IMPROV_ERROR_UNKNOWN = 0xff,
} improv_error_t;

typedef enum {
    IMPROV_CMD_WIFI_SETTINGS = 0x01,
    IMPROV_CMD_GET_CURRENT_STATE = 0x02,
    IMPROV_CMD_GET_DEVICE_INFO = 0x03,
    IMPROV_CMD_GET_WIFI_NETWORKS = 0x04,
} improv_cmd_t;

/* Byte-at-a-time reader. Bytes that are not part of a packet are skipped, so
 * the reader resynchronizes after noise or a corrupt packet. */
typedef struct {
    uint8_t buf[6 + 3 + IMPROV_MAX_DATA + 1];
    size_t n;
} improv_reader_t;

typedef struct {
    uint8_t type;
    uint8_t len;
    const uint8_t *data; /* points into the reader; valid until the next feed */
} improv_packet_t;

typedef enum {
    IMPROV_FEED_MORE = 0,   /* keep feeding */
    IMPROV_FEED_PACKET,     /* *out holds a packet with a good checksum */
    IMPROV_FEED_BAD_PACKET, /* a framed packet failed its checksum or version */
} improv_feed_t;

void improv_reader_init(improv_reader_t *r);
improv_feed_t improv_reader_feed(improv_reader_t *r, uint8_t byte, improv_packet_t *out);

/* An RPC packet's data: command, length, payload. Returns false when the
 * inner length does not match. */
bool improv_rpc_split(const improv_packet_t *p, uint8_t *cmd, const uint8_t **payload, uint8_t *len);

/* Wi-Fi settings payload: ssid length, ssid, password length, password.
 * Copies both with a terminator. Returns false on a malformed payload, an
 * empty or too long SSID, or a too long password. */
bool improv_parse_wifi(const uint8_t *payload, uint8_t len, char *ssid, size_t ssid_cap, char *password,
                       size_t password_cap);

/* Builds a packet into out (at least IMPROV_MAX_PACKET bytes). Returns its
 * length, or 0 if data is too long. */
size_t improv_build(uint8_t type, const uint8_t *data, size_t len, uint8_t *out, size_t cap);

/* RPC result data: command, total length, then each string as length and
 * bytes. Returns the packet length, or 0 if the strings do not fit. */
size_t improv_build_result(uint8_t cmd, const char *const *strings, size_t count, uint8_t *out, size_t cap);

#ifdef __cplusplus
}
#endif
