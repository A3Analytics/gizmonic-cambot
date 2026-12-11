#pragma once

/* NVS storage for cambot_config_t. ESP-IDF only; the logic it relies on is in
 * cambot_config.h and is host tested. */

#include "cambot_config.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Defaults, then every stored field that passes validation. *found is false
 * when nothing has been saved yet. Call after nvs_flash_init(). */
esp_err_t cambot_config_load(cambot_config_t *cfg, bool *found);

/* Validate, then store every field and the schema version. */
esp_err_t cambot_config_save(const cambot_config_t *cfg);

/* As cambot_config_save, and record the hash of the secrets.h seed. */
esp_err_t cambot_config_save_seeded(const cambot_config_t *cfg, uint32_t seed_hash);

/* The hash stored by the last cambot_config_save_seeded(), if any. */
bool cambot_config_seed_hash(uint32_t *out);

/* One line naming which settings are set. Never prints secrets. */
void cambot_config_log(const cambot_config_t *cfg);

#ifdef __cplusplus
}
#endif
