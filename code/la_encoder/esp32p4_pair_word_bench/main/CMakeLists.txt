idf_component_register(
    SRCS "esp32p4_pair_word_bench.c"
         "ppa_poll_wait/ppa_poll_wait_benchmark.c"
         "la_pair_word_pipeline.c"
    INCLUDE_DIRS "."
    REQUIRES esp_driver_dma esp_driver_gpio esp_driver_ppa esp_mm esp_timer heap
)

target_compile_options(${COMPONENT_LIB} PRIVATE
    -O3
)
