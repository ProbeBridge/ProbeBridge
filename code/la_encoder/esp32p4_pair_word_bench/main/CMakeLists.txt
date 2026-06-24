idf_component_register(
    SRCS "esp32p4_pair_word_bench.c"
         "ppa_width_sweep/ppa_width_sweep_benchmark.c"
         "la_pair_word_pipeline.c"
    INCLUDE_DIRS "."
    PRIV_INCLUDE_DIRS "$ENV{IDF_PATH}/components/esp_driver_dma/src"
    REQUIRES esp_driver_bitscrambler esp_driver_dma esp_driver_gpio esp_driver_ppa esp_mm esp_timer heap
)

target_compile_options(${COMPONENT_LIB} PRIVATE
    -O3
)
