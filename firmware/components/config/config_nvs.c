/* Camera settings in NVS, namespace "cambot". One string per field, plus a
 * schema version and the hash of the last secrets.h seed. Values are never
 * logged; only field names are. */

#include "cambot_config_nvs.h"

#include <stdio.h>
#include <string.h>

#include "nvs.h"

#define NS "cambot"
#define KEY_VERSION "version"
#define KEY_SEED_HASH "seed_hash"

esp_err_t cambot_config_load(cambot_config_t *cfg, bool *found) {
    cambot_config_defaults(cfg);
    *found = false;
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NS, NVS_READONLY, &nvs);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK; /* never saved */
    }
    if (err != ESP_OK) {
        return err;
    }
    uint8_t version = 0;
    if (nvs_get_u8(nvs, KEY_VERSION, &version) != ESP_OK) {
        nvs_close(nvs);
        return ESP_OK;
    }
    if (version > CAMBOT_CONFIG_VERSION) {
        /* Written by newer firmware (a rollback). Read what still fits. */
        printf("config=newer version=%u\n", version);
    }
    *found = true;

    size_t count = 0;
    const cambot_config_field_t *fields = cambot_config_fields(&count);
    for (size_t i = 0; i < count; i++) {
        char *dst = (char *)cfg + fields[i].offset;
        size_t len = fields[i].cap;
        err = nvs_get_str(nvs, fields[i].key, dst, &len);
        if (err == ESP_ERR_NVS_NOT_FOUND) {
            continue; /* keep the default */
        }
        if (err != ESP_OK || cambot_config_check(fields[i].key, dst) != CAMBOT_CONFIG_OK) {
            printf("config=reset field=%s err=%s\n", fields[i].key, esp_err_to_name(err));
            cambot_config_t defaults;
            cambot_config_defaults(&defaults);
            memcpy(dst, (const char *)&defaults + fields[i].offset, fields[i].cap);
        }
    }
    nvs_close(nvs);
    return ESP_OK;
}

static esp_err_t save(const cambot_config_t *cfg, const uint32_t *seed_hash) {
    const char *bad = NULL;
    if (cambot_config_validate(cfg, &bad) != CAMBOT_CONFIG_OK) {
        printf("config=refused field=%s\n", bad ? bad : "?");
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        return err;
    }
    size_t count = 0;
    const cambot_config_field_t *fields = cambot_config_fields(&count);
    for (size_t i = 0; i < count && err == ESP_OK; i++) {
        err = nvs_set_str(nvs, fields[i].key, (const char *)cfg + fields[i].offset);
    }
    if (err == ESP_OK) {
        err = nvs_set_u8(nvs, KEY_VERSION, CAMBOT_CONFIG_VERSION);
    }
    if (err == ESP_OK && seed_hash) {
        err = nvs_set_u32(nvs, KEY_SEED_HASH, *seed_hash);
    }
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    nvs_close(nvs);
    return err;
}

esp_err_t cambot_config_save(const cambot_config_t *cfg) {
    return save(cfg, NULL);
}

esp_err_t cambot_config_save_seeded(const cambot_config_t *cfg, uint32_t seed_hash) {
    return save(cfg, &seed_hash);
}

bool cambot_config_seed_hash(uint32_t *out) {
    nvs_handle_t nvs;
    if (nvs_open(NS, NVS_READONLY, &nvs) != ESP_OK) {
        return false;
    }
    bool ok = nvs_get_u32(nvs, KEY_SEED_HASH, out) == ESP_OK;
    nvs_close(nvs);
    return ok;
}

void cambot_config_log(const cambot_config_t *cfg) {
    /* Field names and set/unset only; secrets never reach the log. */
    printf("config ssid=%s tz=%s orientation=%s face_mask=%s face_model=%s registrar=%s api_token=%s openai=%s anthropic=%s jev=%s\n",
           cfg->wifi_ssid[0] ? cfg->wifi_ssid : "(unset)", cfg->tz, cfg->orientation, cfg->face_mask, cfg->face_model,
           cfg->registrar_url[0] ? "set" : "unset",
           cfg->api_token[0] ? "set" : "unset", cfg->openai_key[0] ? "set" : "unset",
           cfg->anthropic_key[0] ? "set" : "unset", cfg->jev_key[0] ? "set" : "unset");
}
