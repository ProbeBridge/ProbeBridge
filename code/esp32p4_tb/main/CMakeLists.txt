set(P4_TB_SRCS "esp32p4_tb.c")

if(P4_TB_ENABLE_DSI_TX_SMOKE)
    list(APPEND P4_TB_SRCS
         "esp32p4_dsi_tx_smoke.c"
         "esp32p4_dsi_fpga_spi.c")
endif()

idf_component_register(
    SRCS ${P4_TB_SRCS}
    INCLUDE_DIRS "."
    REQUIRES esp_driver_gpio esp_driver_parlio esp_mm
    PRIV_REQUIRES esp_driver_spi esp_hw_support esp_lcd esp_hal_lcd soc
)

if(P4_TB_ENABLE_DSI_TX_SMOKE)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE P4_TB_ENABLE_DSI_TX_SMOKE=1)
else()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE P4_TB_ENABLE_DSI_TX_SMOKE=0)
endif()
