#pragma once

#include <stdint.h>

#include "tusb.h"

bool hb_la_chmajor_bench_control_xfer_cb(
    uint8_t rhport, uint8_t stage,
    tusb_control_request_t const *request);
