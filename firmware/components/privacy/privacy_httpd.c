#include "cambot_privacy.h"

/* The LAN side of the egress stage. After the handler refactor these two
 * calls collapse into the cambot_sink_t JPEG writer, so every sink (LAN,
 * cloud relay, thumbnail push) passes through cambot_privacy_filter(). */

esp_err_t cambot_privacy_httpd_send_jpeg(httpd_req_t *req, const uint8_t *jpeg, size_t len) {
    cambot_privacy_frame_t safe;
    esp_err_t err = cambot_privacy_filter(jpeg, len, &safe);
    if (err != ESP_OK) {
        httpd_resp_set_status(req, "503 Service Unavailable");
        httpd_resp_set_type(req, "text/plain");
        httpd_resp_set_hdr(req, "X-Cambot-Privacy", "dropped");
        return httpd_resp_sendstr(req, "privacy=dropped\n");
    }
    httpd_resp_set_type(req, "image/jpeg");
    httpd_resp_set_hdr(req, "X-Cambot-Privacy", cambot_privacy_outcome_name(safe.outcome));
    err = httpd_resp_send(req, (const char *)safe.jpeg, (ssize_t)safe.len);
    cambot_privacy_done(&safe);
    return err;
}

esp_err_t cambot_privacy_httpd_send_chunk(httpd_req_t *req, const uint8_t *jpeg, size_t len) {
    cambot_privacy_frame_t safe;
    if (cambot_privacy_filter(jpeg, len, &safe) != ESP_OK) {
        /* Skip the frame; the stream goes on. */
        return ESP_OK;
    }
    esp_err_t err = httpd_resp_send_chunk(req, (const char *)safe.jpeg, (ssize_t)safe.len);
    cambot_privacy_done(&safe);
    return err;
}
