option(HBPROBE_ENABLE_CSI_RX_SMOKE "Enable isolated ESP32-P4 MIPI CSI RX smoke path" OFF)
option(HBPROBE_ENABLE_CSI_CAPTURE "Enable triggered E3 CSI capture and USB export" OFF)
option(HBPROBE_ENABLE_OV2710_DIAG "Probe an OV2710 on GPIO0/7/8 during startup" OFF)
option(HBPROBE_ENABLE_UVC_H264 "Expose the OV2710 CSI stream as a UVC H.264 camera" OFF)

if(HBPROBE_ENABLE_UVC_H264)
    include("${CMAKE_CURRENT_LIST_DIR}/../cmake/apply_tinyusb_uvc_h264.cmake")
    include("${CMAKE_CURRENT_LIST_DIR}/../cmake/apply_esp_h264_windows_profile.cmake")
endif()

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
if(HBPROBE_ENABLE_OV2710_DIAG)
    list(APPEND HBPROBE_OPTIONAL_SRCS
        "hbprobe_ov2710_diag.c"
        "hbprobe_ov2710_csi.c"
    )
endif()
if(HBPROBE_ENABLE_UVC_H264)
    list(APPEND HBPROBE_OPTIONAL_SRCS
        "hbprobe_hdr.c"
        "hbprobe_uvc_h264.c"
        "hbprobe_ov2710_csi.c"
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
if(HBPROBE_ENABLE_OV2710_DIAG)
    idf_component_optional_requires(PRIVATE esp_driver_cam esp_driver_i2c esp_cam_sensor)
endif()
if(HBPROBE_ENABLE_UVC_H264)
    idf_component_optional_requires(PRIVATE
        esp_driver_cam
        esp_driver_isp
        esp_driver_i2c
        esp_driver_jpeg
        esp_cam_sensor
        esp_h264
    )
    idf_component_get_property(HBPROBE_TINYUSB_LIB espressif__tinyusb COMPONENT_LIB)
    target_compile_definitions(${HBPROBE_TINYUSB_LIB} PUBLIC
        CFG_TUD_VIDEO=1
        CFG_TUD_VIDEO_STREAMING=2
        # HS bulk endpoints still use a 512-byte wMaxPacketSize.  Group 32
        # packets per DWC2 transfer so the Preview stream cannot starve the
        # latency-sensitive H.264 stream with packet callbacks.
        CFG_TUD_VIDEO_STREAMING_EP_BUFSIZE=16384
        CFG_TUD_VIDEO_STREAMING_BULK=1
    )
    target_compile_definitions(${COMPONENT_LIB} PRIVATE HBPROBE_ENABLE_UVC_H264=1)
    # HDR fusion is the latency-critical 2 MPixel CPU path.  Keep the rest of
    # the firmware at the project-wide size/speed setting, but allow GCC's
    # full inlining and loop optimization for this algorithm translation unit.
    set_source_files_properties("hbprobe_hdr.c" PROPERTIES COMPILE_OPTIONS "-O3")
else()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE HBPROBE_ENABLE_UVC_H264=0)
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

if(HBPROBE_ENABLE_OV2710_DIAG)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE HBPROBE_ENABLE_OV2710_DIAG=1)
else()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE HBPROBE_ENABLE_OV2710_DIAG=0)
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
