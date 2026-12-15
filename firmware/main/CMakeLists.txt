# secrets.h is optional. When present, bringup.c seeds the camera's stored
# settings from it; without it the camera boots unconfigured and waits for
# setup. Do not commit secrets.h.

idf_component_register(
    SRCS "bringup.c" "setup_page.c" "mdns_service.c" "health_http.c" "auth_http.c" "settings_http.c"
    INCLUDE_DIRS "."
    REQUIRES esp_wifi esp_event esp_netif nvs_flash esp_http_server esp_http_client spi_flash timebase recorder llm privacy app_update config json improv esp_timer mdns health auth mbedtls esp_driver_gpio httpwork
)
