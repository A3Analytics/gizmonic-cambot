set(srcs "privacy.c" "privacy_httpd.c" "privacy_live.c" "live_frame.c")
set(priv_requires esp_timer)
if(CONFIG_CAMBOT_PRIVACY)
    list(APPEND srcs "mask.c" "scene.c")
    list(APPEND priv_requires espressif__esp_new_jpeg)
endif()
if(CONFIG_CAMBOT_PRIVACY_USE_ESPDL)
    list(APPEND srcs "face_detect.cpp" "espdl_alloc.c")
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
    # Serve esp-dl's default allocations from PSRAM (espdl_alloc.c).
    target_link_libraries(${COMPONENT_LIB} INTERFACE
        "-Wl,--wrap=_ZN2dl4tool14malloc_alignedEjm"
        "-Wl,--wrap=_ZN2dl4tool14calloc_alignedEjjm"
        "-Wl,-u,__wrap__ZN2dl4tool14malloc_alignedEjm"
        "-Wl,-u,__wrap__ZN2dl4tool14calloc_alignedEjjm")
endif()
