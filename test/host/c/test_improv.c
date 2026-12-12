#include <stdio.h>
#include <string.h>

#include "cambot_improv.h"

static int failures;
#define CHECK(x)                                                    \
    do {                                                            \
        if (!(x)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); \
            failures++;                                             \
        }                                                           \
    } while (0)

/* Feed bytes; return how many good packets came out, keeping the last. */
static int feed_all(improv_reader_t *r, const uint8_t *b, size_t n, improv_packet_t *last, int *bad) {
    int good = 0;
    for (size_t i = 0; i < n; i++) {
        improv_packet_t p;
        improv_feed_t f = improv_reader_feed(r, b[i], &p);
        if (f == IMPROV_FEED_PACKET) {
            good++;
            *last = p;
        } else if (f == IMPROV_FEED_BAD_PACKET && bad) {
            (*bad)++;
        }
    }
    return good;
}

int main(void) {
    uint8_t pkt[IMPROV_MAX_PACKET];

    /* Known packet from the spec's layout: current state = provisioned. */
    uint8_t state = IMPROV_STATE_PROVISIONED;
    size_t n = improv_build(IMPROV_TYPE_CURRENT_STATE, &state, 1, pkt, sizeof pkt);
    const uint8_t expect[] = {'I', 'M', 'P', 'R', 'O', 'V', 1, 1, 1, 4, 0, '\n'};
    uint8_t sum = 0;
    for (int i = 0; i < 10; i++) {
        sum += expect[i];
    }
    CHECK(n == sizeof expect);
    CHECK(memcmp(pkt, expect, 10) == 0);
    CHECK(pkt[10] == sum);
    CHECK(pkt[11] == '\n');

    /* A Wi-Fi settings RPC, as a browser would send it, wrapped in log noise
     * and starting with a false "IMP". */
    const char *ssid = "Lab IoT", *pass = "correct horse";
    uint8_t rpc[2 + 1 + 7 + 1 + 13];
    rpc[0] = IMPROV_CMD_WIFI_SETTINGS;
    rpc[1] = sizeof rpc - 2;
    rpc[2] = 7;
    memcpy(rpc + 3, ssid, 7);
    rpc[10] = 13;
    memcpy(rpc + 11, pass, 13);
    uint8_t wire[256];
    size_t w = 0;
    memcpy(wire + w, "I (123) wifi: IMPIIMPROV", 24);
    w += 18; /* "I (123) wifi: IMPI" then the packet's own header follows */
    size_t pn = improv_build(IMPROV_TYPE_RPC, rpc, sizeof rpc, pkt, sizeof pkt);
    memcpy(wire + w, pkt, pn);
    w += pn;

    improv_reader_t r;
    improv_reader_init(&r);
    improv_packet_t got;
    int bad = 0;
    CHECK(feed_all(&r, wire, w, &got, &bad) == 1);
    CHECK(bad == 0);
    uint8_t cmd, plen;
    const uint8_t *payload;
    CHECK(improv_rpc_split(&got, &cmd, &payload, &plen));
    CHECK(cmd == IMPROV_CMD_WIFI_SETTINGS);
    char s[33], p[65];
    CHECK(improv_parse_wifi(payload, plen, s, sizeof s, p, sizeof p));
    CHECK(strcmp(s, ssid) == 0 && strcmp(p, pass) == 0);

    /* Open network: empty password. */
    uint8_t open[] = {3, 'a', 'b', 'c', 0};
    CHECK(improv_parse_wifi(open, sizeof open, s, sizeof s, p, sizeof p) && p[0] == '\0');
    /* Malformed payloads. */
    uint8_t empty_ssid[] = {0, 0};
    CHECK(!improv_parse_wifi(empty_ssid, sizeof empty_ssid, s, sizeof s, p, sizeof p));
    uint8_t short_payload[] = {5, 'a', 'b'};
    CHECK(!improv_parse_wifi(short_payload, sizeof short_payload, s, sizeof s, p, sizeof p));
    uint8_t extra[] = {1, 'a', 1, 'b', 'X'};
    CHECK(!improv_parse_wifi(extra, sizeof extra, s, sizeof s, p, sizeof p));
    uint8_t long_ssid[2 + 40] = {40};
    CHECK(!improv_parse_wifi(long_ssid, sizeof long_ssid, s, sizeof s, p, sizeof p));

    /* A corrupt checksum is reported, and the next packet still reads. */
    pn = improv_build(IMPROV_TYPE_RPC, rpc, sizeof rpc, pkt, sizeof pkt);
    pkt[pn - 2] ^= 0x55;
    bad = 0;
    CHECK(feed_all(&r, pkt, pn, &got, &bad) == 0);
    CHECK(bad == 1);
    uint8_t ask[] = {IMPROV_CMD_GET_CURRENT_STATE, 0};
    pn = improv_build(IMPROV_TYPE_RPC, ask, sizeof ask, pkt, sizeof pkt);
    CHECK(feed_all(&r, pkt, pn, &got, NULL) == 1);
    CHECK(improv_rpc_split(&got, &cmd, &payload, &plen) && cmd == IMPROV_CMD_GET_CURRENT_STATE && plen == 0);

    /* Inner length that disagrees with the packet length. */
    uint8_t lying[] = {IMPROV_CMD_GET_DEVICE_INFO, 5};
    pn = improv_build(IMPROV_TYPE_RPC, lying, sizeof lying, pkt, sizeof pkt);
    CHECK(feed_all(&r, pkt, pn, &got, NULL) == 1);
    CHECK(!improv_rpc_split(&got, &cmd, &payload, &plen));

    /* Wrong version is rejected. */
    pn = improv_build(IMPROV_TYPE_RPC, ask, sizeof ask, pkt, sizeof pkt);
    pkt[6] = 2;
    pkt[pn - 2] = 0;
    for (size_t i = 0; i < pn - 2; i++) {
        pkt[pn - 2] += pkt[i];
    }
    bad = 0;
    CHECK(feed_all(&r, pkt, pn, &got, &bad) == 0 && bad == 1);

    /* RPC result with a redirect URL. */
    const char *url[] = {"http://192.168.1.42/setup#code=ABCD"};
    pn = improv_build_result(IMPROV_CMD_WIFI_SETTINGS, url, 1, pkt, sizeof pkt);
    CHECK(pn > 0);
    CHECK(feed_all(&r, pkt, pn, &got, NULL) == 1);
    CHECK(got.type == IMPROV_TYPE_RPC_RESULT);
    CHECK(got.data[0] == IMPROV_CMD_WIFI_SETTINGS);
    CHECK(got.data[1] == got.len - 2);
    CHECK(got.data[2] == strlen(url[0]) && memcmp(got.data + 3, url[0], strlen(url[0])) == 0);

    /* Empty result ends a network list. */
    pn = improv_build_result(IMPROV_CMD_GET_WIFI_NETWORKS, NULL, 0, pkt, sizeof pkt);
    CHECK(feed_all(&r, pkt, pn, &got, NULL) == 1 && got.len == 2 && got.data[1] == 0);

    /* Strings that do not fit are refused, not truncated. */
    char big[300];
    memset(big, 'x', sizeof big - 1);
    big[sizeof big - 1] = '\0';
    const char *too_big[] = {big};
    CHECK(improv_build_result(IMPROV_CMD_GET_DEVICE_INFO, too_big, 1, pkt, sizeof pkt) == 0);

    if (failures) {
        fprintf(stderr, "%d failures\n", failures);
        return 1;
    }
    return 0;
}
