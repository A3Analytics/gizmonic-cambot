idf_component_register(
    SRCS "recorder.c" "recorder_http.c" "cambot_clock.c" "indexer.c"
    INCLUDE_DIRS "include"
    REQUIRES nvs_flash fatfs sdmmc esp_driver_sdmmc vfs mbedtls esp_http_server esp_timer json esp32-camera store timebase index llm privacy httpwork
)
