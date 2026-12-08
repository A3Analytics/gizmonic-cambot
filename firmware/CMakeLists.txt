cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# The privacy build (sdkconfig.privacy) pulls esp-dl; it keeps its own lock
# file so it does not rewrite dependencies.lock for the default build.
if(DEFINED CAMBOT_DEPENDENCIES_LOCK)
    idf_build_set_property(DEPENDENCIES_LOCK "${CMAKE_CURRENT_LIST_DIR}/${CAMBOT_DEPENDENCIES_LOCK}")
endif()
project(cambot_bringup)
