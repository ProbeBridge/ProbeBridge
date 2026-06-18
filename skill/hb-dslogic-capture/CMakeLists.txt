cmake_minimum_required(VERSION 3.16)

project(hb-dslogic-capture C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(HBVIEW_ROOT "/Users/franklong/esp/HBView" CACHE PATH "HBView/DSView source tree")

find_package(PkgConfig REQUIRED)
pkg_check_modules(GLIB REQUIRED glib-2.0)
pkg_check_modules(LIBUSB REQUIRED libusb-1.0)
pkg_check_modules(FFTW REQUIRED fftw3)

find_package(ZLIB REQUIRED)
find_package(Threads REQUIRED)

set(HBVIEW_SRCS
    ${HBVIEW_ROOT}/libsigrok4DSL/version.c
    ${HBVIEW_ROOT}/libsigrok4DSL/strutil.c
    ${HBVIEW_ROOT}/libsigrok4DSL/std.c
    ${HBVIEW_ROOT}/libsigrok4DSL/session_driver.c
    ${HBVIEW_ROOT}/libsigrok4DSL/session.c
    ${HBVIEW_ROOT}/libsigrok4DSL/log.c
    ${HBVIEW_ROOT}/libsigrok4DSL/hwdriver.c
    ${HBVIEW_ROOT}/libsigrok4DSL/error.c
    ${HBVIEW_ROOT}/libsigrok4DSL/backend.c
    ${HBVIEW_ROOT}/libsigrok4DSL/output/output.c
    ${HBVIEW_ROOT}/libsigrok4DSL/input/input.c
    ${HBVIEW_ROOT}/libsigrok4DSL/hardware/demo/demo.c
    ${HBVIEW_ROOT}/libsigrok4DSL/input/in_binary.c
    ${HBVIEW_ROOT}/libsigrok4DSL/input/in_vcd.c
    ${HBVIEW_ROOT}/libsigrok4DSL/input/in_wav.c
    ${HBVIEW_ROOT}/libsigrok4DSL/output/csv.c
    ${HBVIEW_ROOT}/libsigrok4DSL/output/gnuplot.c
    ${HBVIEW_ROOT}/libsigrok4DSL/output/srzip.c
    ${HBVIEW_ROOT}/libsigrok4DSL/output/vcd.c
    ${HBVIEW_ROOT}/libsigrok4DSL/hardware/DSL/dslogic.c
    ${HBVIEW_ROOT}/libsigrok4DSL/hardware/common/usb.c
    ${HBVIEW_ROOT}/libsigrok4DSL/hardware/common/ezusb.c
    ${HBVIEW_ROOT}/libsigrok4DSL/trigger.c
    ${HBVIEW_ROOT}/libsigrok4DSL/dsdevice.c
    ${HBVIEW_ROOT}/libsigrok4DSL/hardware/DSL/dscope.c
    ${HBVIEW_ROOT}/libsigrok4DSL/hardware/DSL/command.c
    ${HBVIEW_ROOT}/libsigrok4DSL/hardware/DSL/dsl.c
    ${HBVIEW_ROOT}/libsigrok4DSL/lib_main.c
    ${HBVIEW_ROOT}/common/minizip/zip.c
    ${HBVIEW_ROOT}/common/minizip/unzip.c
    ${HBVIEW_ROOT}/common/minizip/ioapi.c
    ${HBVIEW_ROOT}/common/log/xlog.c
)

add_executable(hb-dslogic-capture
    src/hb_dslogic_capture.c
    ${HBVIEW_SRCS}
)

target_include_directories(hb-dslogic-capture PRIVATE
    ${HBVIEW_ROOT}
    ${HBVIEW_ROOT}/libsigrok4DSL
    ${HBVIEW_ROOT}/common
    /opt/homebrew/include
    ${GLIB_INCLUDE_DIRS}
    ${LIBUSB_INCLUDE_DIRS}
    ${FFTW_INCLUDE_DIRS}
)

target_compile_options(hb-dslogic-capture PRIVATE
    -Wall
    -Wextra
    -Wno-unused-parameter
    -Wno-missing-field-initializers
)

target_link_directories(hb-dslogic-capture PRIVATE
    ${GLIB_LIBRARY_DIRS}
    ${LIBUSB_LIBRARY_DIRS}
    ${FFTW_LIBRARY_DIRS}
)

target_link_libraries(hb-dslogic-capture PRIVATE
    ${GLIB_LIBRARIES}
    ${LIBUSB_LIBRARIES}
    ${FFTW_LIBRARIES}
    ZLIB::ZLIB
    Threads::Threads
)
