idf_component_register(
    SRCS "timebase.c" "timesync.c" "tz.c"
    INCLUDE_DIRS "include"
    REQUIRES lwip esp_netif esp_http_client esp_timer esp_event
)
