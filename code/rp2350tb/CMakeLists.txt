cmake_minimum_required(VERSION 3.13)

set(PICO_BOARD pico2 CACHE STRING "Target board")

if(NOT DEFINED PICO_SDK_PATH)
    if(DEFINED ENV{PICO_SDK_PATH})
        set(PICO_SDK_PATH "$ENV{PICO_SDK_PATH}" CACHE PATH "Path to the Pico SDK")
    else()
        set(PICO_SDK_PATH "G:/agent_test_project/rpi_pico/pico-sdk" CACHE PATH "Path to the Pico SDK")
    endif()
endif()

include(${PICO_SDK_PATH}/external/pico_sdk_import.cmake)

project(parallel_tx_hid C CXX ASM)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

pico_sdk_init()

add_executable(parallel_tx_hid
    src/main.c
    src/parallel_tx.c
    src/usb_hid_boot.c
    src/usb_descriptors.c
)

target_include_directories(parallel_tx_hid PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/src
)

target_link_libraries(parallel_tx_hid
    pico_stdlib
    hardware_clocks
    hardware_dma
    hardware_irq
    hardware_pio
    pico_unique_id
)

target_compile_definitions(parallel_tx_hid PRIVATE
    PICO_STDIO_USB_USE_DEFAULT_DESCRIPTORS=0
    CFG_TUD_HID=1
    CFG_TUD_HID_EP_BUFSIZE=64
    USB_HID_BOOT_PID=0x4010
    USB_HID_BOOT_PRODUCT="RP2350 Parallel TX"
)

pico_enable_stdio_usb(parallel_tx_hid 1)
pico_enable_stdio_uart(parallel_tx_hid 0)

pico_add_extra_outputs(parallel_tx_hid)
