idf_component_register(
    SRCS "esp32p4_tb.c"
    INCLUDE_DIRS "."
    REQUIRES esp_driver_gpio esp_driver_parlio esp_mm
)
