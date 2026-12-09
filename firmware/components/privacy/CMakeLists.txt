set(srcs "privacy.c" "privacy_httpd.c")
set(priv_requires esp_timer)
if(CONFIG_CAMBOT_PRIVACY)
    list(APPEND srcs "mask.c")
    list(APPEND priv_requires espressif__esp_new_jpeg)
endif()
if(CONFIG_CAMBOT_PRIVACY_USE_ESPDL)
    list(APPEND srcs "face_detect.cpp")
    list(APPEND priv_requires espressif__human_face_detect)
endif()

idf_component_register(
    SRCS ${srcs}
    INCLUDE_DIRS "include"
    REQUIRES esp_http_server
    PRIV_REQUIRES ${priv_requires}
)

if(CONFIG_CAMBOT_PRIVACY_USE_ESPDL)
    # esp-dl's published S3 latencies assume -O2. Keep the rest of the
    # firmware at the project's optimisation level.
    idf_component_get_property(espdl_lib espressif__esp-dl COMPONENT_LIB)
    target_compile_options(${espdl_lib} PRIVATE -O2)
    target_compile_options(${COMPONENT_LIB} PRIVATE -O2)
endif()
