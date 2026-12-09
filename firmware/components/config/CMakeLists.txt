idf_component_register(
    SRCS "cambot_config.c" "config_nvs.c"
    INCLUDE_DIRS "include"
    REQUIRES nvs_flash
)
