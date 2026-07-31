option(HBPROBE_ENABLE_CSI_RX_SMOKE "Enable isolated ESP32-P4 MIPI CSI RX smoke path" OFF)
option(HBPROBE_ENABLE_CSI_CAPTURE "Enable triggered E3 CSI capture and USB export" OFF)

set(HBPROBE_OPTIONAL_SRCS "")
if(HBPROBE_ENABLE_CSI_RX_SMOKE)
    list(APPEND HBPROBE_OPTIONAL_SRCS
        "hbprobe_csi_rx_smoke.c"
    )
endif()
if(HBPROBE_ENABLE_CSI_CAPTURE)
    list(APPEND HBPROBE_OPTIONAL_SRCS
        "hbprobe_capture_ring.c"
        "hbprobe_csi_capture.c"
        "hbprobe_csi_capture_usb.c"
        "hbprobe_e3_stream_wire.c"
    )
endif()
if(HBPROBE_ENABLE_DSI_TX)
    list(APPEND HBPROBE_OPTIONAL_SRCS
        "hbprobe_dsi_payload.c"
        "hbprobe_dsi_tx.c"
    )
endif()

idf_component_register(
    SRCS
        "main.c"
        "usb_descriptors.c"
        "hbprobe_dap.c"
        "hbprobe_dedicated_io.c"
        "hbprobe_gowin_prog.c"
        "hbprobe_jtag_io.c"
        "hbprobe_fpga_spi.c"
        "hbprobe_csi_hw_owner.c"
        "hbprobe_usb_stream_owner.c"
        "hb_la_encoder.c"
        "hb_la_input.c"
        "hb_la_bs_verify.c"
        "hb_la_bs_standalone_debug.c"
        "hb_la_parlio_raw_debug.c"
        "hb_la_chmajor_bench.c"
        "hbprobe_la.c"
        "hbprobe_profile.c"
        "hbprobe_swo.c"
        "cmsis_dap/DAP.c"
        "cmsis_dap/DAP_queue.c"
        "cmsis_dap/SW_DP.c"
        "cmsis_dap/JTAG_DP.c"
        "cmsis_dap/DAP_vendor_stub.c"
        ${HBPROBE_OPTIONAL_SRCS}
    INCLUDE_DIRS "." "cmsis_dap"
    REQUIRES esp_driver_bitscrambler esp_driver_dma esp_driver_gpio esp_driver_ledc esp_driver_parlio esp_driver_rmt esp_driver_spi esp_driver_uart esp_hw_support esp_mm esp_timer
)

if(HBPROBE_ENABLE_CSI_RX_SMOKE OR HBPROBE_ENABLE_CSI_CAPTURE)
    idf_component_optional_requires(PRIVATE esp_driver_cam esp_driver_isp)
endif()

if(HBPROBE_ENABLE_CSI_CAPTURE)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE HBPROBE_ENABLE_CSI_CAPTURE=1)
else()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE HBPROBE_ENABLE_CSI_CAPTURE=0)
endif()
if(HBPROBE_ENABLE_DSI_TX)
    idf_component_optional_requires(PRIVATE esp_lcd esp_hal_lcd soc)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE HBPROBE_ENABLE_DSI_TX=1)
else()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE HBPROBE_ENABLE_DSI_TX=0)
endif()
set(HB_LA_PINMAP "" CACHE STRING "LA RX pin map: auto, windows, or macos")
option(HBPROBE_ENABLE_PARLIO_RX "Enable LA PARLIO RX product/debug capture paths" OFF)
if(HBPROBE_ENABLE_PARLIO_RX)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE HBPROBE_ENABLE_PARLIO_RX=1)
else()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE HBPROBE_ENABLE_PARLIO_RX=0)
endif()

if(HBPROBE_ENABLE_CSI_RX_SMOKE)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE HBPROBE_ENABLE_CSI_RX_SMOKE=1)
else()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE HBPROBE_ENABLE_CSI_RX_SMOKE=0)
endif()

if(HB_LA_PINMAP STREQUAL "windows")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE HB_LA_PINMAP_WINDOWS=1)
elseif(HB_LA_PINMAP STREQUAL "macos")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE HB_LA_PINMAP_WINDOWS=0)
elseif(CMAKE_HOST_WIN32)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE HB_LA_PINMAP_WINDOWS=1)
else()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE HB_LA_PINMAP_WINDOWS=0)
endif()
