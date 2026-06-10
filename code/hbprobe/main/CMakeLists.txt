idf_component_register(
    SRCS
        "main.c"
    INCLUDE_DIRS "."
    REQUIRES esp_driver_gpio esp_driver_parlio esp_driver_uart esp_driver_dma esp_hw_support esp_mm esp_hal_parlio esp_hal_dma
)
