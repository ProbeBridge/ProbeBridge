cmake_minimum_required(VERSION 3.16)

option(P4_TB_ENABLE_DSI_TX_SMOKE
       "Build the isolated ESP32-P4 MIPI DSI TX smoke console"
       OFF)

if(P4_TB_ENABLE_DSI_TX_SMOKE)
    if(NOT SDKCONFIG_DEFAULTS)
        set(SDKCONFIG_DEFAULTS "sdkconfig.defaults")
    endif()
    list(APPEND SDKCONFIG_DEFAULTS "sdkconfig.dsi.defaults")
    list(APPEND EXTRA_COMPONENT_DIRS
         "${CMAKE_CURRENT_LIST_DIR}/dsi_components")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

add_compile_options("-msmall-data-limit=0")

project(esp32p4_tb)
