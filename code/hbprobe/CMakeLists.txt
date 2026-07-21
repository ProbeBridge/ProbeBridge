cmake_minimum_required(VERSION 3.16)

option(HBPROBE_ENABLE_DSI_TX
       "Enable guarded ESP32-P4 DSI TX payload benchmark control"
       ON)

if(HBPROBE_ENABLE_DSI_TX)
    if(NOT SDKCONFIG_DEFAULTS)
        set(SDKCONFIG_DEFAULTS "sdkconfig.defaults")
    endif()
    list(APPEND SDKCONFIG_DEFAULTS "sdkconfig.dsi.defaults")
    list(APPEND EXTRA_COMPONENT_DIRS
         "${CMAKE_CURRENT_LIST_DIR}/dsi_components")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

add_compile_options("-msmall-data-limit=0")

project(hbprobe)
