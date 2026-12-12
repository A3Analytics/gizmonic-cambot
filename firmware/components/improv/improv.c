#include "cambot_improv.h"

#include <string.h>

static const uint8_t HEADER[6] = {'I', 'M', 'P', 'R', 'O', 'V'};

static uint8_t checksum(const uint8_t *bytes, size_t n) {
    uint32_t sum = 0;
    for (size_t i = 0; i < n; i++) {
        sum += bytes[i];
    }
    return (uint8_t)sum;
}

void improv_reader_init(improv_reader_t *r) {
    r->n = 0;
}

/* After a mismatch, keep the longest tail of buf that could still start a
 * header, so "IIMPROV" is not lost. */
static void resync(improv_reader_t *r) {
    for (size_t start = 1; start < r->n; start++) {
        size_t keep = r->n - start;
        if (keep <= sizeof HEADER && memcmp(r->buf + start, HEADER, keep) == 0) {
            memmove(r->buf, r->buf + start, keep);
            r->n = keep;
            return;
        }
    }
    r->n = 0;
}

improv_feed_t improv_reader_feed(improv_reader_t *r, uint8_t byte, improv_packet_t *out) {
    r->buf[r->n++] = byte;
    if (r->n <= sizeof HEADER) {
        if (r->buf[r->n - 1] != HEADER[r->n - 1]) {
            resync(r);
        }
        return IMPROV_FEED_MORE;
    }
    if (r->n < 9) {
        return IMPROV_FEED_MORE; /* version, type, length */
    }
    size_t len = r->buf[8];
    size_t total = 9 + len + 1;
    if (r->n < total) {
        return IMPROV_FEED_MORE;
    }
    bool ok = r->buf[6] == IMPROV_VERSION && checksum(r->buf, total - 1) == r->buf[total - 1];
    r->n = 0;
    if (!ok) {
        return IMPROV_FEED_BAD_PACKET;
    }
    out->type = r->buf[7];
    out->len = (uint8_t)len;
    out->data = r->buf + 9;
    return IMPROV_FEED_PACKET;
}

bool improv_rpc_split(const improv_packet_t *p, uint8_t *cmd, const uint8_t **payload, uint8_t *len) {
    if (p->type != IMPROV_TYPE_RPC || p->len < 2 || p->data[1] != p->len - 2) {
        return false;
    }
    *cmd = p->data[0];
    *payload = p->data + 2;
    *len = p->data[1];
    return true;
}

bool improv_parse_wifi(const uint8_t *payload, uint8_t len, char *ssid, size_t ssid_cap, char *password,
                       size_t password_cap) {
    if (len < 2) {
        return false;
    }
    size_t ssid_len = payload[0];
    if (ssid_len == 0 || ssid_len >= ssid_cap || 1 + ssid_len + 1 > len) {
        return false;
    }
    size_t pass_len = payload[1 + ssid_len];
    if (pass_len >= password_cap || 1 + ssid_len + 1 + pass_len != len) {
        return false;
    }
    memcpy(ssid, payload + 1, ssid_len);
    ssid[ssid_len] = '\0';
    memcpy(password, payload + 2 + ssid_len, pass_len);
    password[pass_len] = '\0';
    return true;
}

size_t improv_build(uint8_t type, const uint8_t *data, size_t len, uint8_t *out, size_t cap) {
    size_t total = 9 + len + 2;
    if (len > IMPROV_MAX_DATA || total > cap) {
        return 0;
    }
    memcpy(out, HEADER, sizeof HEADER);
    out[6] = IMPROV_VERSION;
    out[7] = type;
    out[8] = (uint8_t)len;
    if (len) {
        memcpy(out + 9, data, len);
    }
    out[9 + len] = checksum(out, 9 + len);
    out[10 + len] = '\n';
    return total;
}

size_t improv_build_result(uint8_t cmd, const char *const *strings, size_t count, uint8_t *out, size_t cap) {
    uint8_t data[IMPROV_MAX_DATA];
    size_t n = 2;
    for (size_t i = 0; i < count; i++) {
        size_t s = strlen(strings[i]);
        if (s > 255 || n + 1 + s > sizeof data) {
            return 0;
        }
        data[n++] = (uint8_t)s;
        memcpy(data + n, strings[i], s);
        n += s;
    }
    data[0] = cmd;
    data[1] = (uint8_t)(n - 2);
    return improv_build(IMPROV_TYPE_RPC_RESULT, data, n, out, cap);
}
