idf_component_register(
    SRCS
        "main.c"
        "usb_descriptors.c"
        "hbprobe_dap.c"
        "hbprobe_dedicated_io.c"
        "hbprobe_la.c"
        "hbprobe_profile.c"
        "hbprobe_swo.c"
        "cmsis_dap/DAP.c"
        "cmsis_dap/DAP_queue.c"
        "cmsis_dap/SW_DP.c"
        "cmsis_dap/DAP_vendor_stub.c"
    INCLUDE_DIRS "." "cmsis_dap"
    REQUIRES esp_driver_bitscrambler esp_driver_dma esp_driver_gpio esp_driver_ledc esp_driver_parlio esp_driver_rmt esp_driver_spi esp_driver_uart esp_hw_support esp_mm esp_timer
)

target_bitscrambler_add_src("la_rx_chmajor_4s_16ch.bsasm")
target_bitscrambler_add_src("la_rx_chmajor_8s_8ch.bsasm")
