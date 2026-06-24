idf_component_register(
    SRCS "esp32p4_pair_word_bench.c"
         "bs_loopback_pair_major8/bs_loopback_pair_major8_benchmark.c"
         "la_pair_word_pipeline.c"
    INCLUDE_DIRS "."
    PRIV_INCLUDE_DIRS "G:/esp32-s3/esp-idf/components/esp_driver_dma/src"
    REQUIRES esp_driver_bitscrambler esp_driver_dma esp_driver_gpio esp_driver_ppa esp_mm esp_timer heap
)

target_bitscrambler_add_src(
    "bs_loopback_pair_major8/bs_pair0_16ch_4s_pair_major.bsasm"
)
target_bitscrambler_add_src(
    "bs_loopback_pair_major8/bs_pair1_16ch_4s_pair_major.bsasm"
)
target_bitscrambler_add_src(
    "bs_loopback_pair_major8/bs_pair2_16ch_4s_pair_major.bsasm"
)
target_bitscrambler_add_src(
    "bs_loopback_pair_major8/bs_pair3_16ch_4s_pair_major.bsasm"
)
target_bitscrambler_add_src(
    "bs_loopback_pair_major8/bs_pair4_16ch_4s_pair_major.bsasm"
)
target_bitscrambler_add_src(
    "bs_loopback_pair_major8/bs_pair5_16ch_4s_pair_major.bsasm"
)
target_bitscrambler_add_src(
    "bs_loopback_pair_major8/bs_pair6_16ch_4s_pair_major.bsasm"
)
target_bitscrambler_add_src(
    "bs_loopback_pair_major8/bs_pair7_16ch_4s_pair_major.bsasm"
)

target_compile_options(${COMPONENT_LIB} PRIVATE
    -O3
)
