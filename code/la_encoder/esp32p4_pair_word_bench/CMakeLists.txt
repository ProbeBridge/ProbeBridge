cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

add_compile_options("-msmall-data-limit=0")

project(la_encoder_p4_pair_word_bench)
