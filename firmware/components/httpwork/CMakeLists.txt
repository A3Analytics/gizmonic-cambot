idf_component_register(
    SRCS "busy.c" "http_work.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_http_server
)
