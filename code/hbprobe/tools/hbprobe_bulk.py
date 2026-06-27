#!/usr/bin/env python3
import argparse
import array
import json
import os
import queue
import subprocess
import struct
import sys
import threading
import time
import zipfile
from collections import Counter

import usb.core
import usb.util

try:
    import libusb_package
except ImportError:
    libusb_package = None

try:
    import usb1
except ImportError:
    usb1 = None

VID = 0x0D28
PID = 0x0205
EP_OUT = 0x01
EP_IN = 0x81
EP_BRIDGE_OUT = 0x02
EP_BRIDGE_IN = 0x82
EP_BRIDGE_OUT1 = 0x07
EP_BRIDGE_IN1 = 0x87
EP_LA_OUT = 0x03
EP_LA_IN0 = 0x85
EP_LA_IN1 = 0x86
INTERFACE_DAP = 2
INTERFACE_BRIDGE = 3
INTERFACE_LA = 4

LA_RAW_DIRECT_DEFAULT_PAYLOAD_BYTES = 4 * 1024 * 1024
LA_RAW_DIRECT_STOP_GUARD_BYTES = 3 * 1024 * 1024
LA_RAW_PRODUCT_RX_BYTES = 32768
LA_PRLE_PRODUCT_PSRAM_BYTES = 30 * 1024 * 1024
LA_PRODUCT_DEFAULT_STORAGE_BYTES = LA_PRLE_PRODUCT_PSRAM_BYTES
LA_RESULT_STREAMING_LIVE = "streaming_live"
LA_RESULT_BOUNDED_COMPLETE = "bounded_complete"
LA_RESULT_BOUNDED_FULL = "bounded_full"
LA_RESULT_CAPTURE_OVERFLOW = "capture_overflow"
LA_PRODUCT_SUMMARY_SCHEMA_VERSION = 1

REQ_SET_MODE = 0x01
REQ_RESET = 0x02
REQ_GET_STATS = 0x03
REQ_SET_SWD_SPI_ACCEL = 0x07
REQ_GET_SWD_SPI_STATUS = 0x09
REQ_SET_SWD_IO_MODE = 0x0A
REQ_SET_SWD_DELAY = 0x0B
REQ_GET_SWD_DELAY = 0x0C
REQ_GPIO_PIN_TEST = 0x0F
REQ_GPIO_PIN_READ = 0x10
REQ_BOOT_ROM_EP0 = 0x11
REQ_USB_DEBUG_STATUS = 0x12
REQ_PSRAM_BENCH = 0x13
REQ_PSRAM_REG_DUMP = 0x14
REQ_PSRAM_BENCH_CONFIG = 0x15
REQ_PSRAM_DMA_RING_BENCH = 0x16
REQ_PSRAM_DMA2D_BENCH = 0x17
REQ_LA_START = 0x30
REQ_LA_STOP = 0x31
REQ_LA_STATUS = 0x32
REQ_LA_RESET = 0x33
REQ_LA_DEBUG_CAPTURE_START = 0x34
REQ_LA_DEBUG_CAPTURE_CLEAR = 0x35
REQ_LA_DEBUG_CAPTURE_INFO = 0x36
REQ_LA_DEBUG_CAPTURE_READ = 0x37
REQ_LA_LOOPBACK_SET = 0x38
REQ_LA_LOOPBACK_INFO = 0x39
REQ_LA_PATTERN_START = 0x3A
REQ_LA_PATTERN_STOP = 0x3B
REQ_LA_PATTERN_INFO = 0x3C
REQ_LA_PACK_BENCH = 0x3D
REQ_LA_BENCH_RX_COUNT_START = 0x3E
REQ_LA_BENCH_RX_MEMCPY_START = 0x3F
REQ_LA_BENCH_RX_STOP = 0x40
REQ_LA_RAW_MEM_SET_BUFFER = 0x41
REQ_LA_RAW_MEM_COUNT_START = 0x42
REQ_LA_RAW_MEM_COPY_START = 0x43
REQ_LA_RAW_MEM_STOP = 0x44
REQ_LA_RAW_MEM_SET_TARGET = 0x45
REQ_LA_RAW_MEM_SET_RX_BYTES = 0x46
REQ_LA_RAW_MEM_DIRECT_INTERNAL_START = 0x47
REQ_LA_RAW_MEM_DIRECT_PSRAM_START = 0x48
REQ_LA_RAW_MEM_SET_DIRECT_BUFFER = 0x49
REQ_LA_RAW_MEM_SET_SETUP_ONLY = 0x4A
REQ_LA_PATTERN_CLOCK_START = 0x4B
REQ_LA_PATTERN_CLOCK_STOP = 0x4C
REQ_LA_RAW_MEM_READ = 0x4D
REQ_LA_GPIO_TRIGGER_START = 0x4E
REQ_LA_GPIO_TRIGGER_STOP = 0x4F
REQ_LA_GPIO_TRIGGER_SET_POST_BYTES = 0x50
REQ_LA_RAW_MEM_RELEASE = 0x51
REQ_LA_RLE_BENCH_CONFIG = 0x52
REQ_LA_RLE_BENCH = 0x53
REQ_LA_RAW_MEM_SET_FORMAT = 0x54
REQ_LA_WORD_RLE_BENCH_CONFIG = 0x55
REQ_LA_WORD_RLE_BENCH = 0x56
REQ_LA_COMP_POLICY = 0x57
REQ_LA_EP_IN_BENCH_CONFIG = 0x58
REQ_LA_EP_IN_BENCH_START = 0x59
REQ_LA_EP_IN_BENCH_STOP = 0x5A
REQ_LA_EP_IN_BENCH_STATUS = 0x5B
REQ_USB_DWC2_STATUS = 0x5C
REQ_LA_PRLE_BENCH_CONFIG = 0x5D
REQ_LA_PRLE_BENCH_START = 0x5E
REQ_LA_PRLE_BENCH_STOP = 0x5F
REQ_LA_PRLE_BENCH_STATUS = 0x60
REQ_LA_HW_PATTERN_CONFIG = 0x61
REQ_LA_HW_PATTERN_START = 0x62
REQ_LA_HW_PATTERN_STOP = 0x63
REQ_LA_HW_PATTERN_INFO = 0x64
REQ_LA_PRLE_BENCH_READ = 0x65
REQ_LA_PRLE_STREAM_START = 0x66
REQ_LA_PRLE_STREAM_STOP = 0x67
REQ_LA_RAW_MEM_SET_CLOCK = 0x68
REQ_LA_PRLE_CHANNEL_MAP = 0x69

MODE_IDLE = 0
MODE_SINK = 1
MODE_SOURCE = 2
MODE_ECHO = 3

DAP_VENDOR_BOOT_ROM = 0x85
DAP_VENDOR_BOOT_ROM_KEY = 0x42
DAP_VENDOR_TRACE_ENABLE_IDCODE_ONCE = 0x86
DAP_VENDOR_TRACE_DISABLE = 0x87
DAP_VENDOR_TRACE_CLEAR = 0x88
DAP_VENDOR_TRACE_GET_INFO = 0x89
DAP_VENDOR_TRACE_READ = 0x8A
DAP_VENDOR_SWD_BENCH_SINGLE_TRANSFER = 0x8B
DAP_VENDOR_SWD_BENCH_GENERIC_TRANSFER = 0x8C
DAP_VENDOR_SWD_MEM_BENCH = 0x8D
DAP_VENDOR_SWD_MEM_BLOCK = 0x8E
DAP_VENDOR_SWD_MEM_RAW_BLOCK = 0x8F

DAP_CONNECT = 0x02
DAP_TRANSFER_CONFIGURE = 0x04
DAP_TRANSFER = 0x05
DAP_SWJ_CLOCK = 0x11
DAP_SWJ_SEQUENCE = 0x12
DAP_SWD_CONFIGURE = 0x13
DAP_PORT_SWD = 0x01
DAP_OK = 0x00
DAP_TRANSFER_OK = 0x01
DAP_TRANSFER_RNW = 1 << 1

SWD_IO_MODES = {
    "gpio": 0,
    "spi-split": 1,
    "spi-req": 2,
    "spi-rx32": 3,
    "spi-byte": 4,
    "dedicated": 5,
    "spi-data32": 6,
    "dedic-spi-data32": 7,
    "dedic-spi-data33": 8,
    "dedic-spi-data34": 9,
}

LA_PACK_PATTERNS = {
    "all-zero": 0,
    "all-one": 1,
    "alt-5a": 2,
    "random": 3,
    "walking": 4,
}

LA_RLE_LAYOUTS = {
    "16x4": 1,
    "8x8": 2,
}

LA_RLE_SCENARIOS = {
    "spi-dense": 1,
}

LA_RLE_IMPLS = {
    "bitwise": 0,
    "entropy-fast": 1,
}

LA_COMP_POLICIES = {
    "auto": 0,
    "raw": 1,
    "rle": 2,
}

CTRL_OUT = 0x40
CTRL_IN = 0xC0

STATS_FMT = "<IHHQQQQQII"
STATS_MAGIC = 0x48535034
USB_DEBUG_STATUS_FMT = "<IHH" + ("I" * 17)
USB_DEBUG_STATUS_MAGIC = 0x48425547
USB_DWC2_STATUS_FMT = "<IHH" + ("I" * 37)
USB_DWC2_STATUS_MAGIC = 0x48445532
SWD_STATUS_FMT = "<" + "I" * 35
SWD_STATUS_MAGIC = 0x53575049
SWD_DELAY_FMT = "<" + "I" * 16
SWD_DELAY_MAGIC = 0x53445744
LA_STATUS_FMT = (
    "<IHH" + ("I" * 5) + ("Q" * 3) + ("I" * 69) + ("Q" * 2) +
    ("I" * 7) + ("Q" * 2) + ("I" * 3) + "Q" + ("I" * 2) + "Q" +
    ("I" * 18) + "Q" + ("I" * 13) + ("Q" * 11) +
    ("I" * 7) + ("Q" * 2) + "I" + "Q" + ("I" * 4) + ("Q" * 2) +
    ("I" * 2) + ("Q" * 5) + ("I" * 6)
)
LA_STATUS_MAGIC = 0x4C415348
LA_PACK_BENCH_FMT = "<" + ("I" * 22)
LA_PACK_BENCH_MAGIC = 0x4C41504B
LA_RLE_BENCH_FMT = "<" + ("I" * 63)
LA_RLE_BENCH_MAGIC = 0x4C415242
LA_WORD_RLE_BENCH_FMT = "<" + ("I" * 77)
LA_WORD_RLE_BENCH_MAGIC = 0x4C415752
LA_EP_IN_BENCH_FMT = "<IHH" + ("I" * 36) + ("Q" * 3)
LA_EP_IN_BENCH_MAGIC = 0x4C414550
LA_EP_IN_BENCH_BLOCK_FMT = "<IHHQIIII"
LA_EP_IN_BENCH_BLOCK_MAGIC = 0x42495045
LA_EP_IN_BENCH_BLOCK_MAGIC_BYTES = struct.pack("<I", LA_EP_IN_BENCH_BLOCK_MAGIC)
LA_PRLE_BENCH_FMT = "<IHH" + ("I" * 263) + ("Q" * 12)
LA_PRLE_BENCH_MAGIC = 0x4C415052
LA_PRLE_CHANNEL_MAP_FMT = "<IHH" + ("I" * 11) + "16B16B"
LA_PRLE_CHANNEL_MAP_MAGIC = 0x504D414C
LA_PRLE_BLOCK_HEADER_FMT = "<IHHIIQIIIIIIQQ"
LA_PRLE_BLOCK_HEADER_MAGIC = 0x424C5250
LA_PRLE_DEFAULT_STREAM_CHUNK_SIZE = 65024
LA_PRLE_ASYNC_SAFE_STREAM_CHUNK_SIZE = 512
LA_PRLE_ASYNC_SAFE_DEPTH = 16
LA_PRLE_PRODUCT_ASYNC_STREAM_CHUNK_SIZE = 65536
LA_PRLE_PRODUCT_ASYNC_DEPTH = 8
LA_PRLE_PAIR_FRAME_MAGIC = 0x3150525A
LA_PRLE_PAIR_FRAME_FLAG_GROUP_RAW_16CH_4S = 0x00000004
LA_PRLE_FULL_STOP_REASONS = {
    0: "none",
    1: "psram_low_free",
    2: "raw_ring_pressure",
    3: "psram_no_free",
}
LA_CHANNEL_HEADER_FMT = "<BBBBII"
LA_CHANNEL_HEADER_SIZE = struct.calcsize(LA_CHANNEL_HEADER_FMT)
LA_ENCODING_RAW = 0
LA_ENCODING_WORD_RLE = 2
LA_WORD_RLE_UNIT_BYTES = 8
LA_HW_PATTERN_FMT = "<IHH" + ("I" * 12)
LA_HW_PATTERN_MAGIC = 0x4C414857
LA_PRLE_BENCH_KEYS = (
    "magic", "version", "reserved", "active", "done", "sample_rate_hz",
    "active_channels", "channel_mask", "rx_bytes", "raw_block_bytes",
    "raw_block_count", "psram_buffer_bytes", "psram_write_offset",
    "psram_wrap_count", "psram_segment_bytes", "psram_segment_count",
    "psram_segment_index", "psram_segment_offset",
    "psram_segment_advance_count", "psram_segment_pad_bytes",
    "direct_mode", "direct_payload_bytes", "direct_block_bytes",
    "direct_block_count", "direct_completed_blocks", "direct_encoded_blocks",
    "direct_overwrite_risk_count", "direct_edata_out_of_range_count",
    "direct_origin_valid", "direct_origin_offset",
    "direct_last_submit_offset",
    "dma2d_write_count", "dma2d_write_avg_us", "dma2d_write_max_us",
    "dma2d_last_error",
    "partial_callback_count", "partial_min_bytes",
    "partial_avg_bytes", "partial_max_bytes", "raw_queue_high_watermark",
    "raw_overflow", "encode_overflow", "psram_overflow",
    "late_callback_count", "frame_count", "rle_frame_count",
    "raw_frame_count", "last_rle_mask", "last_raw_mask",
    "last_frame_bytes", "min_frame_bytes", "avg_frame_bytes",
    "max_frame_bytes", "compression_ratio_x1000", "encode_avg_us",
    "encode_max_us", "psram_write_avg_us", "psram_write_max_us",
    "total_avg_us", "total_max_us", "callback_avg_us", "callback_max_us",
    "capture_elapsed_us", "stop_requested", "stop_completed", "checksum",
    "last_error", "internal_free_bytes", "internal_largest_free_block",
    "psram_free_bytes", "psram_largest_free_block",
    "psram_block_bytes", "psram_block_header_bytes",
    "psram_block_payload_bytes", "psram_block_count",
    "psram_block_write_index", "psram_block_ready_count",
    "psram_block_free_count", "psram_block_filling",
    "psram_block_finalized_count", "psram_block_header_write_count",
    "psram_block_header_error_count", "psram_block_frame_split_count",
    "psram_block_padding_bytes", "psram_block_overflow_count",
    "psram_block_last_sequence_low", "psram_block_last_payload_bytes",
    "psram_full_stop_requested", "psram_full_stop_reason",
    "psram_full_stop_threshold_blocks", "psram_full_stop_free_count",
    "psram_full_stop_ready_count", "psram_full_stop_inflight_count",
    "psram_full_stop_sequence_low", "psram_full_stop_block_index",
    "usb_stream_active", "usb_stream_ep_count", "usb_stream_ready_count",
    "usb_stream_inflight_count", "usb_stream_submit_count",
    "usb_stream_complete_count", "usb_stream_claim_fail_count",
    "usb_stream_xfer_fail_count", "usb_stream_stale_complete_count",
    "usb_stream_inflight_mask", "usb_stream_current_block",
    "usb_stream_block_bytes", "usb_stream_cache_sync_count",
    "usb_stream_cache_sync_avg_us", "usb_stream_cache_sync_max_us",
    "usb_stream_last_error",
    "prle_seq_ready_count", "prle_seq_ready_first_low",
    "prle_seq_ready_last_low", "prle_seq_ready_missing_count",
    "prle_seq_ready_error_count", "prle_seq_ready_duplicate_count",
    "prle_seq_submit_count", "prle_seq_submit_first_low",
    "prle_seq_submit_last_low", "prle_seq_submit_missing_count",
    "prle_seq_submit_error_count", "prle_seq_submit_duplicate_count",
    "prle_seq_complete_count", "prle_seq_complete_first_low",
    "prle_seq_complete_last_low", "prle_seq_complete_missing_count",
    "prle_seq_complete_error_count", "prle_seq_complete_duplicate_count",
    "usb_stream_inflight_seq0_low", "usb_stream_inflight_seq1_low",
    "hot_tick_cpu_hz", "hot_tick_ring_count", "hot_tick_ring_write_index",
    "hot_block_interval_us", "hot_isr_direct_queue_avg_us",
    "hot_isr_direct_queue_max_us", "hot_raw_msync_avg_us",
    "hot_raw_msync_max_us", "hot_pair_encode_avg_us",
    "hot_pair_encode_max_us", "hot_pair_local_avg_us",
    "hot_pair_local_max_us", "hot_pair_wait_avg_us",
    "hot_pair_wait_max_us", "hot_frame_compact_avg_us",
    "hot_frame_compact_max_us", "hot_append_avg_us",
    "hot_append_max_us", "hot_stage_acquire_avg_us",
    "hot_stage_acquire_max_us", "hot_stage_copy_avg_us",
    "hot_stage_copy_max_us", "hot_stage_finalize_avg_us",
    "hot_stage_finalize_max_us", "hot_psram_writer_avg_us",
    "hot_psram_writer_max_us", "hot_usb_submit_avg_us",
    "hot_usb_submit_max_us", "hot_total_over_interval_x1000",
    "hot_encode_over_interval_x1000", "hot_append_over_interval_x1000",
    "hot_pair_worker_enabled", "hot_pair_worker_timeout_count",
    "hot_stage_acquire_fail_count",
    "entropy_precheck_sample_words", "entropy_precheck_ratio_num",
    "entropy_precheck_ratio_den", "entropy_precheck_count",
    "entropy_precheck_raw_forced_count",
    "entropy_precheck_rle_allowed_count",
    "entropy_precheck_avg_us", "entropy_precheck_max_us",
    "profile_pair_rle_emit_count",
    "profile_pair_rle_emit_avg_us", "profile_pair_rle_emit_max_us",
    "profile_pair_rle_abort_count",
    "profile_pair_raw_emit_count",
    "profile_pair_raw_emit_avg_us", "profile_pair_raw_emit_max_us",
    "profile_pair_raw_entropy_count", "profile_group_raw_fast_count",
    "profile_compact_memmove_count", "profile_compact_memmove_bytes",
    "direct_block_worker_count",
    "direct_block_worker0_blocks", "direct_block_worker1_blocks",
    "direct_block_worker0_avg_us", "direct_block_worker0_max_us",
    "direct_block_worker1_avg_us", "direct_block_worker1_max_us",
    "direct_block_worker0_encode_avg_us",
    "direct_block_worker0_encode_max_us",
    "direct_block_worker1_encode_avg_us",
    "direct_block_worker1_encode_max_us",
    "direct_block_psram_count", "direct_block_psram_avg_us",
    "direct_block_psram_max_us", "direct_block_msync_avg_us",
    "direct_block_msync_max_us", "direct_block_alloc_fail_count",
    "direct_block_frame_count",
    "direct_block_worker_active_count",
    "direct_block_worker0_routed", "direct_block_worker1_routed",
    "direct_block_worker0_consumed", "direct_block_worker1_consumed",
    "direct_block_worker0_pending", "direct_block_worker1_pending",
    "direct_block_worker0_queue_high_watermark",
    "direct_block_worker1_queue_high_watermark",
    "cache_counter_enabled", "cache_counter_overflow_count",
    "cache_entropy_count", "cache_entropy_l1_hit",
    "cache_entropy_l1_miss", "cache_entropy_l2_hit",
    "cache_entropy_l2_miss", "cache_entropy_l2_rd",
    "cache_entropy_l2_wr",
    "cache_rle_emit_count", "cache_rle_emit_l1_hit",
    "cache_rle_emit_l1_miss", "cache_rle_emit_l2_hit",
    "cache_rle_emit_l2_miss", "cache_rle_emit_l2_rd",
    "cache_rle_emit_l2_wr",
    "cache_raw_emit_count", "cache_raw_emit_l1_hit",
    "cache_raw_emit_l1_miss", "cache_raw_emit_l2_hit",
    "cache_raw_emit_l2_miss", "cache_raw_emit_l2_rd",
    "cache_raw_emit_l2_wr",
    "cache_stage_copy_count", "cache_stage_copy_l1_hit",
    "cache_stage_copy_l1_miss", "cache_stage_copy_l2_hit",
    "cache_stage_copy_l2_miss", "cache_stage_copy_l2_rd",
    "cache_stage_copy_l2_wr",
    "cache_psram_writer_count", "cache_psram_writer_l1_hit",
    "cache_psram_writer_l1_miss", "cache_psram_writer_l2_hit",
    "cache_psram_writer_l2_miss", "cache_psram_writer_l2_rd",
    "cache_psram_writer_l2_wr",
    "cache_final_msync_count", "cache_final_msync_l1_hit",
    "cache_final_msync_l1_miss", "cache_final_msync_l2_hit",
    "cache_final_msync_l2_miss", "cache_final_msync_l2_rd",
    "cache_final_msync_l2_wr",
    "cache_group_raw_append_count", "cache_group_raw_append_l1_hit",
    "cache_group_raw_append_l1_miss", "cache_group_raw_append_l2_hit",
    "cache_group_raw_append_l2_miss", "cache_group_raw_append_l2_rd",
    "cache_group_raw_append_l2_wr",
    "pair_policy_raw_mask", "pair_policy_mix_mask",
    "last_entropy_raw_mask", "last_user_raw_mask",
    "target_bytes",
    "bytes_observed", "bytes_copied", "raw_bytes_encoded", "bytes_written",
    "observed_bytes_per_sec", "copied_bytes_per_sec",
    "encoded_bytes_per_sec", "written_bytes_per_sec",
    "usb_stream_bytes_submitted", "usb_stream_bytes_completed",
    "usb_stream_bytes_per_sec",
)

LA_PRLE_CHANNEL_MAP_KEYS = (
    "magic", "version", "size", "map_version", "flags", "error",
    "requested_enabled_mask", "requested_raw_mask",
    "resolved_enabled_mask", "resolved_raw_mask",
    "valid_logical_mask", "padding_logical_mask",
    "active_channels", "raw_pair_mask",
)
LA_EP_IN_BENCH_SOURCES = {
    "psram": 0,
    "internal": 1,
    "psram-ring": 2,
}
LA_PRLE_MODES = {
    "copy": 0,
    "copy-partial": 0,
    "direct-internal-pair": 1,
    "direct-internal-block": 2,
}
LA_PRLE_SYNTHETIC_MODES = {
    "all_raw_direct": 0,
    "mixed_raw_rle": 1,
    "rle_abort_to_raw": 2,
    "checker_by_pair": 3,
    "boundary_mix": 4,
}
LA_PRLE_ZC_BLOCK_BYTES = 32256
LA_PRLE_ZC_BLOCK_COUNT = 5
LA_PRLE_ZC_PAYLOAD_BYTES = LA_PRLE_ZC_BLOCK_BYTES * LA_PRLE_ZC_BLOCK_COUNT
LA_PRLE_ZC_OLD_PAYLOAD_BYTES = 192 * 1024
LA_PRLE_ZC_PRE_NODE_ALIGN_PAYLOAD_BYTES = 32320 * 6
LA_PRLE_MIX_SAFE_MAX_SAMPLE_RATE_HZ = 20_000_000
LA_PRLE_MIX_SAFE_CHANNEL_RATE = 240_000_000
LA_PRLE_MIX_SAFE_MARGIN_X1000 = 700
LA_PRLE_40M_MIX_RECOMMENDED_PAIRS = 5
LA_PRLE_40M_MIX_LOW_MARGIN_PAIRS = 6
LA_PRLE_40M_REFERENCE_SAMPLE_RATE_HZ = 40_000_000
LA_HW_PATTERN_KINDS = {
    "spi": 1,
    "uart": 2,
    "pwm": 3,
    "counter": 4,
    "counter12": 5,
    "i2c": 6,
    "walking16": 7,
    "counter16": 8,
    "gray16": 9,
    "counter15clk": 10,
    "gray15clk": 11,
    "counter14clk": 12,
    "gray14clk": 13,
    "density-lowclk": 14,
    "density-mixedclk": 15,
    "density-highclk": 16,
    "counter8clk": 17,
}
PSRAM_BENCH_FMT = "<IHH" + ("I" * 49) + ("Q" * 24)
PSRAM_BENCH_MAGIC = 0x48504250
PSRAM_DMA_RING_BENCH_FMT = "<IHH" + ("I" * 38) + ("Q" * 7)
PSRAM_DMA_RING_BENCH_MAGIC = 0x48504452
PSRAM_DMA2D_BENCH_MAGIC = 0x48504432
PSRAM_REG_DUMP_FMT = "<IHH" + ("I" * 67)
PSRAM_REG_DUMP_MAGIC = 0x48505244
LA_STREAM_SAFE_BYTES_PER_SEC = 20 * 1024 * 1024
LA_DEBUG_CAPTURE_INFO_FMT = "<IHHIIIIII"
LA_DEBUG_CAPTURE_MAGIC = 0x4C414442
LA_LOOPBACK_INFO_FMT = "<IHHIIIII"
LA_LOOPBACK_MAGIC = 0x4C414C42
LA_PATTERN_INFO_FMT = "<IHHIIIIIIIIIIIi"
LA_PATTERN_MAGIC = 0x4C415054
GPIO_PIN_READ_FMT = "<IHH"
GPIO_PIN_READ_MAGIC = 0x4750494F
LA_FRAME_HEADER_FMT = "<IHHIIIIIIIIQ"
LA_FRAME_MAGIC = 0x314C4248
LA_FRAME_HEADER_SIZE = struct.calcsize(LA_FRAME_HEADER_FMT)
TRACE_INFO_FMT = "<" + "I" * 8
TRACE_RECORD_FMT = "<HHI"
TRACE_RECORD_SIZE = struct.calcsize(TRACE_RECORD_FMT)
SWD_BENCH_FMT = "<" + ("I" * 21) + "Q" + ("I" * 2) + "Q" + ("I" * 2) + "Q" + ("I" * 2) + "Q" + ("I" * 2) + "Q"
SWD_BENCH_MAGIC = 0x5344424D
SWD_MEM_BENCH_FMT = "<" + ("I" * 25)
SWD_MEM_BENCH_MAGIC = 0x53444D42
SWD_MEM_BLOCK_MAX_WORDS = 480
SWD_MEM_RAW_BLOCK_MAX_WORDS = 998
SWD_MEM_BENCH_MODES = {
    "write": 0,
    "read": 1,
    "rw": 2,
}
TRACE_TAGS = {
    1: "TRANSFER_START",
    2: "REQUEST_END",
    3: "TURNAROUND_START",
    4: "ACK_SAMPLE",
    5: "ACK_VALUE",
    6: "DATA_START",
    7: "DATA_END",
    8: "PARITY_CHECK",
    9: "TRANSFER_END",
}


def find_device(interface=INTERFACE_DAP, claim=True, configure=True):
    backend = libusb_package.get_libusb1_backend() if libusb_package else None
    dev = usb.core.find(idVendor=VID, idProduct=PID, backend=backend)
    if dev is None:
        raise SystemExit(f"device {VID:04x}:{PID:04x} not found")

    if configure:
        try:
            dev.set_configuration()
        except usb.core.USBError:
            pass

    if claim and os.name != "nt":
        try:
            if dev.is_kernel_driver_active(interface):
                dev.detach_kernel_driver(interface)
        except (NotImplementedError, usb.core.USBError):
            pass

    if claim:
        usb.util.claim_interface(dev, interface)
    return dev


def ctrl_set_mode(dev, mode):
    dev.ctrl_transfer(CTRL_OUT, REQ_SET_MODE, mode, 0, None)


def ctrl_reset(dev):
    dev.ctrl_transfer(CTRL_OUT, REQ_RESET, 0, 0, None)


def ctrl_stats(dev):
    raw = bytes(dev.ctrl_transfer(CTRL_IN, REQ_GET_STATS, 0, 0, struct.calcsize(STATS_FMT)))
    stats = struct.unpack(STATS_FMT, raw)
    if stats[0] != STATS_MAGIC:
        raise RuntimeError("bad stats magic")
    keys = (
        "magic",
        "version",
        "mode",
        "rx_bytes",
        "tx_bytes",
        "rx_packets",
        "tx_packets",
        "rx_dropped",
        "usb_speed",
        "reserved",
    )
    return dict(zip(keys, stats))


def ctrl_usb_debug_status(dev):
    raw = bytes(dev.ctrl_transfer(CTRL_IN, REQ_USB_DEBUG_STATUS, 0, 0,
                                  struct.calcsize(USB_DEBUG_STATUS_FMT)))
    values = struct.unpack(USB_DEBUG_STATUS_FMT, raw)
    if values[0] != USB_DEBUG_STATUS_MAGIC:
        raise RuntimeError("bad USB debug status magic")
    keys = (
        "magic", "version", "reserved", "mounted", "suspended", "ready",
        "speed", "vendor_open_mask", "reset_count", "open_calls",
        "open_failures", "dap_open_calls", "bridge_open_calls",
        "la_open_calls", "last_open_itf", "last_open_num_eps",
        "last_open_return_len", "last_open_failed_ep", "opened_out_ep_mask",
        "opened_in_ep_mask",
    )
    return dict(zip(keys, values))


def ctrl_psram_bench_config(dev, selector, value):
    dev.ctrl_transfer(CTRL_OUT, REQ_PSRAM_BENCH_CONFIG,
                      int(selector) & 0xFFFF, int(value) & 0xFFFF, None,
                      timeout=5000)


def ctrl_psram_bench(dev, buffer_bytes, iterations, dma_burst, verify,
                     chunk_bytes=32768, dma_transfer_bytes=4095,
                     alignment_bytes=64, outstanding=1, page_cross=False):
    buffer_kib = max(64, int(buffer_bytes) // 1024)
    if buffer_kib > 0xFFFF:
        buffer_kib = 0xFFFF
    if dma_burst not in (0, 16, 32, 64, 128):
        raise ValueError("dma_burst must be 16, 32, 64, or 128")
    ctrl_psram_bench_config(dev, 1, chunk_bytes)
    ctrl_psram_bench_config(dev, 2, dma_transfer_bytes)
    ctrl_psram_bench_config(dev, 3, alignment_bytes)
    ctrl_psram_bench_config(dev, 4, outstanding)
    ctrl_psram_bench_config(dev, 5, 1 if page_cross else 0)
    ctrl_psram_bench_config(dev, 6, dma_burst)
    index = iterations & 0xFF
    if verify:
        index |= 0x8000
    raw = bytes(dev.ctrl_transfer(CTRL_IN, REQ_PSRAM_BENCH,
                                  buffer_kib & 0xFFFF, index & 0xFFFF,
                                  struct.calcsize(PSRAM_BENCH_FMT),
                                  timeout=30000))
    values = struct.unpack(PSRAM_BENCH_FMT, raw)
    if values[0] != PSRAM_BENCH_MAGIC:
        raise RuntimeError("bad PSRAM benchmark magic")
    keys = (
        "magic", "version", "reserved", "buffer_bytes", "iterations",
        "psram_free_before", "psram_largest_before",
        "psram_free_after", "psram_largest_after",
        "internal_free_before", "internal_largest_before",
        "internal_chunk_bytes", "alloc_error", "checksum",
        "dma_error", "dma_chunk_bytes", "dma_psram_chunk_bytes",
        "dma_burst_size", "verify_error", "verify_checks",
        "bench_chunk_bytes", "dma_transfer_bytes", "alignment_bytes",
        "page_cross_requested", "src_offset_bytes", "dst_offset_bytes",
        "src_addr_low", "dst_addr_low", "src_cross_2k_count",
        "dst_cross_2k_count", "transfer_count", "dma_outstanding",
        "dma_async_error", "dma_async_submit_count",
        "dma_async_complete_count", "dma_async_max_inflight",
        "axi_dma_misc_conf", "axi_dma_weight_en", "axi_dma_arb_timeout",
        "axi_dma_in_conf0_ch0", "axi_dma_in_conf0_ch1",
        "axi_dma_in_conf0_ch2", "axi_dma_out_conf0_ch0",
        "axi_dma_out_conf0_ch1", "axi_dma_out_conf0_ch2",
        "axi_dma_in_pri_ch0", "axi_dma_in_pri_ch1", "axi_dma_in_pri_ch2",
        "axi_dma_out_pri_ch0", "axi_dma_out_pri_ch1",
        "axi_dma_out_pri_ch2", "hp_system_tcm_ram_wrr_config",
        "write32_us", "write32_bytes",
        "read32_us", "read32_bytes",
        "memset_us", "memset_bytes",
        "memcpy_psram_to_internal_us", "memcpy_psram_to_internal_bytes",
        "memcpy_internal_to_psram_us", "memcpy_internal_to_psram_bytes",
        "memcpy_psram_to_psram_us", "memcpy_psram_to_psram_bytes",
        "dma_psram_to_internal_us", "dma_psram_to_internal_bytes",
        "dma_internal_to_psram_us", "dma_internal_to_psram_bytes",
        "dma_psram_to_psram_us", "dma_psram_to_psram_bytes",
        "memcpy_internal_to_internal_us", "memcpy_internal_to_internal_bytes",
        "dma_internal_to_internal_us", "dma_internal_to_internal_bytes",
        "dma_async_psram_to_psram_us", "dma_async_psram_to_psram_bytes",
    )
    return dict(zip(keys, values))


def ctrl_psram_dma_ring_bench(dev, buffer_bytes, iterations, verify,
                              direction, descriptor_bytes, data_burst,
                              descriptor_burst, link_in_psram, priority,
                              weight, request=REQ_PSRAM_DMA_RING_BENCH,
                              magic=PSRAM_DMA_RING_BENCH_MAGIC):
    direction_map = {
        "p2p": 0,
        "psram-to-psram": 0,
        "write": 1,
        "internal-to-psram": 1,
        "read": 2,
        "psram-to-internal": 2,
    }
    if direction not in direction_map:
        raise ValueError("mode must be p2p, write, or read for psram-dma-ring-bench")
    if data_burst not in (16, 32, 64, 128):
        raise ValueError("data burst must be 16, 32, 64, or 128")
    if descriptor_bytes not in (0, 4095, 8192, 16384, 32768, 65536):
        raise ValueError("descriptor bytes must be 0, 4095, 8192, 16384, 32768, or 65536")

    ctrl_psram_bench_config(dev, 7, direction_map[direction])
    ctrl_psram_bench_config(
        dev, 8, 65535 if descriptor_bytes == 65536 else descriptor_bytes)
    ctrl_psram_bench_config(dev, 9, data_burst)
    ctrl_psram_bench_config(dev, 10, 1 if descriptor_burst else 0)
    ctrl_psram_bench_config(dev, 11, 1 if link_in_psram else 0)
    ctrl_psram_bench_config(dev, 12, priority)
    ctrl_psram_bench_config(dev, 13, weight)

    buffer_kib = max(64, int(buffer_bytes) // 1024)
    if buffer_kib > 0xFFFF:
        buffer_kib = 0xFFFF
    index = iterations & 0xFF
    if verify:
        index |= 0x8000
    raw = bytes(dev.ctrl_transfer(CTRL_IN, request,
                                  buffer_kib & 0xFFFF, index & 0xFFFF,
                                  struct.calcsize(PSRAM_DMA_RING_BENCH_FMT),
                                  timeout=30000))
    values = struct.unpack(PSRAM_DMA_RING_BENCH_FMT, raw)
    if values[0] != magic:
        raise RuntimeError("bad PSRAM DMA benchmark magic")
    keys = (
        "magic", "version", "direction", "buffer_bytes", "iterations",
        "descriptor_payload_bytes", "data_burst_bytes",
        "descriptor_burst_enabled", "link_items_in_psram", "priority",
        "weight", "setup_error", "dma_error", "alloc_error",
        "verify_error", "verify_checks", "tx_node_count", "rx_node_count",
        "tx_int_alignment", "tx_ext_alignment", "rx_int_alignment",
        "rx_ext_alignment", "internal_chunk_bytes", "psram_free_before",
        "psram_largest_before", "psram_free_after", "psram_largest_after",
        "internal_free_before", "internal_largest_before", "src_addr_low",
        "dst_addr_low", "completed", "timeout", "axi_dma_misc_conf",
        "axi_dma_weight_en", "axi_dma_arb_timeout", "axi_dma_in_conf0_ch0",
        "axi_dma_out_conf0_ch0", "axi_dma_in_pri_ch0",
        "axi_dma_out_pri_ch0", "hp_system_tcm_ram_wrr_config",
        "setup_us", "pre_sync_us", "active_us", "post_sync_us",
        "verify_us", "bytes", "external_payload_bytes",
    )
    return dict(zip(keys, values))


def ctrl_psram_reg_dump(dev):
    raw = bytes(dev.ctrl_transfer(CTRL_IN, REQ_PSRAM_REG_DUMP, 0, 0,
                                  struct.calcsize(PSRAM_REG_DUMP_FMT),
                                  timeout=5000))
    values = struct.unpack(PSRAM_REG_DUMP_FMT, raw)
    if values[0] != PSRAM_REG_DUMP_MAGIC:
        raise RuntimeError("bad PSRAM register dump magic")
    keys = (
        "magic", "version", "reserved",
        "sdk_cpu_mhz", "sdk_spiram_enabled", "sdk_spiram_mode_hex",
        "sdk_spiram_use_8line", "sdk_spiram_speed_mhz", "sdk_flash_freq_mhz",
        "sdk_flashmode_dio", "sdk_flashmode_qio", "sdk_cache_l2_size",
        "sdk_cache_line_size", "runtime_cpu_hz", "runtime_xtal_hz",
        "runtime_apb_hz", "runtime_cpll_hz", "runtime_spll_hz",
        "runtime_mpll_hz", "hp_peri_clk_ctrl00", "hp_soc_clk_ctrl0",
        "hp_root_clk_ctrl0", "hp_root_clk_ctrl1", "hp_cpu_clk_status0",
        "psram_clk_src_sel", "psram_core_div_reg", "psram_core_div",
        "psram_src_hz", "psram_core_hz", "mspi2_sram_clk_reg",
        "mspi2_bus_div", "mspi2_bus_hz", "mspi3_clock_reg",
        "mspi3_bus_div", "mspi3_bus_hz", "mspi2_cache_sctrl",
        "mspi2_sram_cmd", "mspi2_sram_drd_cmd", "mspi2_sram_dwr_cmd",
        "mspi2_smem_ddr", "mspi2_ctrl1", "mspi2_cache_fctrl",
        "mspi2_smem_ac", "mspi2_timing_cali", "mspi2_smem_timing_cali",
        "mspi2_int_st", "psram_axi_req_en", "psram_ar_splice_en",
        "psram_aw_splice_en", "psram_ddr_en", "psram_oct_cmd_addr_en",
        "psram_hex_data_en", "psram_rd_dummy_cycles", "psram_wr_dummy_cycles",
        "psram_addr_bits", "psram_rd_cmd_bits", "psram_wr_cmd_bits",
        "psram_rd_cmd_value", "psram_wr_cmd_value", "psram_error_int_bits",
        "flash_clk_src_sel", "flash_core_div_reg", "flash_core_div",
        "flash_src_hz", "flash_core_hz", "flash_clock_reg",
        "flash_bus_div", "flash_bus_hz", "flash_ctrl_reg",
        "flash_mode_bits",
    )
    return dict(zip(keys, values))


def ctrl_set_swd_io_mode(dev, mode, clock_khz):
    value = (mode & 0x0F) | ((clock_khz >> 16) << 4)
    index = clock_khz & 0xFFFF
    dev.ctrl_transfer(CTRL_OUT, REQ_SET_SWD_IO_MODE, value, index, None)


def ctrl_set_swd_spi_accel(dev, enabled, clock_khz):
    value = 1 if enabled else 0
    if enabled:
        value |= (clock_khz >> 16) << 1
    index = clock_khz & 0xFFFF
    dev.ctrl_transfer(CTRL_OUT, REQ_SET_SWD_SPI_ACCEL, value, index, None)


def ctrl_swd_status(dev):
    raw = bytes(dev.ctrl_transfer(CTRL_IN, REQ_GET_SWD_SPI_STATUS, 0, 0, struct.calcsize(SWD_STATUS_FMT)))
    values = struct.unpack(SWD_STATUS_FMT, raw)
    if values[0] != SWD_STATUS_MAGIC:
        raise RuntimeError("bad SWD status magic")
    keys = (
        "magic", "enabled", "requested_hz", "actual_khz", "init_err", "last_err",
        "sequence_calls", "sequence_ok", "sequence_fail", "sequence_skip",
        "request_calls", "write_data_calls", "swj_sequence_calls",
        "swclk_out_sel", "swdio_out_sel", "read_bits_calls", "read_bits_ok",
        "read_bits_fail", "read_3_calls", "read_33_calls", "last_read_count",
        "last_read_raw_lo", "last_read_raw_hi", "last_read_value_lo",
        "last_read_value_hi", "read_actual_khz", "io_mode", "read_32_calls",
        "write_32_calls", "byte_data_fail", "last_read_transform",
        "dedicated_enabled", "dedicated_out_mask", "dedicated_in_mask",
        "dedicated_init_err",
    )
    return dict(zip(keys, values))


def ctrl_la_start(dev, sample_rate_hz, timeout_ms=None):
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_START,
                      (sample_rate_hz >> 16) & 0xFFFF,
                      sample_rate_hz & 0xFFFF, None, timeout_ms)


def ctrl_la_stop(dev):
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_STOP, 0, 0, None)


def ctrl_la_reset(dev):
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_RESET, 0, 0, None)
    try:
        status = ctrl_la_status(dev)
    except usb.core.USBError:
        return
    if int(status.get("usb_inflight") or 0) == 0:
        return
    drain_la_in(dev, 65536, max_reads=32, timeout_ms=100)
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_RESET, 0, 0, None)


def ctrl_la_comp_policy(dev, policy):
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_COMP_POLICY, policy & 0xFFFF, 0, None)


def ctrl_la_status(dev):
    raw = bytes(dev.ctrl_transfer(CTRL_IN, REQ_LA_STATUS, 0, 0, struct.calcsize(LA_STATUS_FMT)))
    values = struct.unpack(LA_STATUS_FMT, raw)
    if values[0] != LA_STATUS_MAGIC:
        raise RuntimeError("bad LA status magic")
    keys = (
        "magic", "version", "state", "sample_rate_hz", "channel_mask",
        "raw_block_size", "comp_block_size", "comp_block_count",
        "raw_bytes", "compressed_bytes", "usb_bytes", "frames",
        "rx_overflow", "comp_overflow", "usb_overflow", "active",
        "usb_open", "usb_inflight", "last_error",
        "la_start_stage", "la_start_error", "la_start_error_line",
        "la_start_result",
        "psram_free_bytes", "psram_largest_free_block",
        "internal_free_bytes", "internal_largest_free_block",
        "usb_transfers", "usb_aggregate_frames",
        "usb_aggregate_max_frames", "usb_aggregate_max_bytes",
        "usb_submit_count", "usb_complete_count",
        "usb_stale_complete_count", "usb_double_free_detected",
        "usb_inflight_high_watermark",
        "partial_callback_count", "partial_callbacks_per_sec",
        "partial_min_bytes",
        "partial_avg_bytes", "partial_max_bytes",
        "raw_bytes_per_sec", "isr_memcpy_bytes_per_sec",
        "raw_ring_high_watermark", "comp_ring_high_watermark",
        "encode_max_us", "encode_avg_us",
        "comp_policy_current", "comp_raw_frame_count",
        "comp_rle_frame_count", "comp_auto_raw_forced_count",
        "comp_auto_rle_attempt_count", "comp_rle_rejected_count",
        "estimated_raw_bytes_per_sec", "auto_raw_safe_limit_bytes_per_sec",
        "comp_auto_raw_bandwidth_forced_count",
        "comp_auto_raw_pressure_forced_count",
        "comp_auto_raw_cooldown_count",
        "comp_rle_attempt_count", "comp_rle_early_abort_count",
        "raw_path_avg_us", "raw_path_max_us",
        "rle_path_avg_us", "rle_path_max_us",
        "compression_ratio_x1000",
        "rle_useful_count", "rle_raw_fallback_count",
        "usb_aggregate_min_frames", "usb_aggregate_avg_frames",
        "usb_aggregate_min_bytes", "usb_aggregate_avg_bytes",
        "capture_elapsed_us",
        "raw_pack_impl", "raw_pack_validated",
        "raw_direct_pack_count", "raw_direct_pack_avg_us", "raw_direct_pack_max_us",
        "raw_lut_pack_count", "raw_lut_pack_avg_us", "raw_lut_pack_max_us",
        "partial_bytes_total", "isr_memcpy_bytes_total",
        "bench_mode", "partial_bytes_per_sec", "benchmark_raw_overflow",
        "callback_avg_us", "callback_max_us",
        "raw_mem_bench_mode", "raw_mem_target_sample_rate_hz",
        "raw_mem_bytes_expected", "raw_mem_bytes_captured",
        "raw_mem_bytes_per_sec", "raw_mem_buffer_bytes",
        "raw_mem_buffer_overflow", "raw_mem_copy_bytes_total",
        "raw_mem_copy_bytes_per_sec", "raw_mem_checksum",
        "raw_mem_target_bytes", "raw_mem_auto_stop",
        "raw_mem_auto_stop_reason", "raw_mem_late_callbacks_after_full",
        "raw_mem_stop_requested_from_isr", "raw_mem_stop_completed_by_task",
        "raw_mem_capture_done", "raw_mem_capture_duration_us",
        "raw_mem_effective_bytes_per_sec", "raw_mem_rx_bytes",
        "raw_mem_direct_mode", "raw_mem_indirect_mount",
        "raw_mem_payload_addr", "raw_mem_payload_size", "raw_mem_payload_caps",
        "raw_mem_edata_addr_min", "raw_mem_edata_addr_max",
        "raw_mem_edata_out_of_range_count", "raw_mem_descriptor_wrap_count",
        "raw_mem_bytes_observed",
        "raw_mem_setup_stage", "raw_mem_setup_error",
        "raw_mem_setup_error_line", "raw_mem_payload_alloc_ok",
        "raw_mem_psram_free_before", "raw_mem_psram_largest_before",
        "raw_mem_psram_free_after_alloc", "raw_mem_psram_largest_after_alloc",
        "raw_mem_receive_call_entered", "raw_mem_receive_call_result",
        "raw_mem_first_callback_seen", "raw_mem_est_descriptor_count",
        "raw_mem_est_descriptor_max_len",
        "raw_mem_start_call_us", "raw_mem_first_callback_us",
        "raw_mem_last_callback_us", "raw_mem_stop_request_us",
        "raw_mem_stop_done_us", "raw_mem_bytes_at_first_callback",
        "raw_mem_bytes_at_last_callback", "raw_mem_theoretical_bytes_per_sec",
        "raw_mem_callback_window_bytes_per_sec",
        "raw_mem_start_to_stop_request_bytes_per_sec",
        "raw_mem_start_to_done_bytes_per_sec",
        "gpio_trigger_enabled", "gpio_trigger_mode",
        "gpio_trigger_same_pad", "gpio_trigger_channel",
        "gpio_trigger_gpio", "gpio_trigger_edge", "gpio_trigger_count",
        "gpio_trigger_first_us", "gpio_trigger_last_us",
        "gpio_trigger_oneshot_disabled", "gpio_trigger_bytes_snapshot",
        "gpio_trigger_descriptor_wrap_snapshot",
        "gpio_trigger_task_notified", "gpio_trigger_stop_requested",
        "gpio_trigger_stop_completed",
        "gpio_trigger_latency_arm_to_isr_us",
        "gpio_trigger_latency_isr_to_task_us",
        "gpio_trigger_debug_toggle_gpio", "gpio_trigger_error",
        "gpio_trigger_arm_us", "gpio_trigger_isr_us",
        "gpio_trigger_task_us", "gpio_trigger_stop_request_us",
        "gpio_trigger_stop_done_us",
        "word_rle_frame_count", "word_rle_last_rle_mask",
        "word_rle_last_raw_mask", "word_rle_fallback_count",
        "word_rle_worker_timeout_count", "word_rle_slot_bytes",
    )
    return dict(zip(keys, values))


def ctrl_la_bench_rx_start(dev, mode, sample_rate_hz):
    request = {
        "count": REQ_LA_BENCH_RX_COUNT_START,
        "memcpy": REQ_LA_BENCH_RX_MEMCPY_START,
    }[mode]
    dev.ctrl_transfer(CTRL_OUT, request,
                      (sample_rate_hz >> 16) & 0xFFFF,
                      sample_rate_hz & 0xFFFF, None)


def ctrl_la_bench_rx_stop(dev):
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_BENCH_RX_STOP, 0, 0, None)


def ctrl_la_raw_mem_set_buffer(dev, buffer_bytes):
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_RAW_MEM_SET_BUFFER,
                      (buffer_bytes >> 16) & 0xFFFF,
                      buffer_bytes & 0xFFFF, None)


def ctrl_la_raw_mem_set_target(dev, target_bytes, auto_stop):
    if target_bytes < 0 or target_bytes > 0x7FFFFFFF:
        raise ValueError("--target-bytes must fit in 31 bits")
    value = ((target_bytes >> 16) & 0x7FFF) | (0x8000 if auto_stop else 0)
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_RAW_MEM_SET_TARGET,
                      value, target_bytes & 0xFFFF, None)


def ctrl_la_raw_mem_set_rx_bytes(dev, rx_bytes):
    if rx_bytes not in (4096, 8192, 16384, 32768):
        raise ValueError("--rx-bytes must be one of 4096, 8192, 16384, 32768")
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_RAW_MEM_SET_RX_BYTES,
                      (rx_bytes >> 16) & 0xFFFF,
                      rx_bytes & 0xFFFF, None)


def ctrl_la_raw_mem_set_format(dev, data_width, layout):
    if data_width not in (8, 16):
        raise ValueError("--data-width must be 8 or 16")
    if layout not in LA_RLE_LAYOUTS.values():
        raise ValueError("--raw-layout must be 16x4 or 8x8")
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_RAW_MEM_SET_FORMAT,
                      data_width & 0xFFFF, layout & 0xFFFF, None)


def ctrl_la_raw_mem_set_clock(dev, mode, rx_clk_gpio, sample_edge):
    modes = {
        "internal": 0,
        "external": 1,
    }
    edges = {
        "neg": 0,
        "pos": 1,
    }
    if mode not in modes:
        raise ValueError("--rx-clock must be internal or external")
    if sample_edge not in edges:
        raise ValueError("--rx-sample-edge must be neg or pos")
    value = modes[mode] | (edges[sample_edge] << 2)
    index = int(rx_clk_gpio) if mode == "external" else 0
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_RAW_MEM_SET_CLOCK,
                      value & 0xFFFF, index & 0xFFFF, None)


def ctrl_la_raw_mem_set_direct_buffer(dev, buffer_bytes):
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_RAW_MEM_SET_DIRECT_BUFFER,
                      (buffer_bytes >> 16) & 0xFFFF,
                      buffer_bytes & 0xFFFF, None)


def ctrl_la_raw_mem_set_setup_only(dev, setup_only):
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_RAW_MEM_SET_SETUP_ONLY,
                      1 if setup_only else 0, 0, None)


def ctrl_la_raw_mem_start(dev, mode, sample_rate_hz, timeout_ms=None):
    request = {
        "count": REQ_LA_RAW_MEM_COUNT_START,
        "copy-psram": REQ_LA_RAW_MEM_COPY_START,
        "direct-internal-dma": REQ_LA_RAW_MEM_DIRECT_INTERNAL_START,
        "direct-psram-dma": REQ_LA_RAW_MEM_DIRECT_PSRAM_START,
    }[mode]
    dev.ctrl_transfer(CTRL_OUT, request,
                      (sample_rate_hz >> 16) & 0xFFFF,
                      sample_rate_hz & 0xFFFF, None, timeout_ms)


def ctrl_la_raw_mem_stop(dev):
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_RAW_MEM_STOP, 0, 0, None)


def ctrl_la_pattern_clock_start(dev, base_hz=20_000_000):
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_PATTERN_CLOCK_START,
                      (base_hz >> 16) & 0xFFFF,
                      base_hz & 0xFFFF, None)


def ctrl_la_pattern_clock_stop(dev):
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_PATTERN_CLOCK_STOP, 0, 0, None)


def ctrl_la_raw_mem_read(dev, offset, length, chunk_size=1024):
    out = bytearray()
    while len(out) < length:
        chunk = min(chunk_size, length - len(out))
        pos = offset + len(out)
        data = bytes(dev.ctrl_transfer(CTRL_IN, REQ_LA_RAW_MEM_READ,
                                       (pos >> 16) & 0xFFFF,
                                       pos & 0xFFFF, chunk))
        if not data:
            break
        out.extend(data)
    return bytes(out)


def ctrl_la_raw_mem_release(dev):
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_RAW_MEM_RELEASE, 0, 0, None)


def ctrl_la_gpio_trigger_set_post_bytes(dev, post_bytes):
    if post_bytes < 0 or post_bytes > 0xFFFFFFFF:
        raise ValueError("--post-samples is too large")
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_GPIO_TRIGGER_SET_POST_BYTES,
                      (post_bytes >> 16) & 0xFFFF,
                      post_bytes & 0xFFFF, None)


def ctrl_la_gpio_trigger_start(dev, mode, trigger_channel, edge,
                               trigger_gpio=None, debug_toggle_gpio=None):
    mode_value = {"idle": 0, "capture": 1}[mode]
    edge_value = {"rising": 0, "falling": 1, "either": 2}[edge]
    if trigger_channel < 0 or trigger_channel > 15:
        raise ValueError("--trigger-channel must be 0..15")
    trigger_plus_one = 0 if trigger_gpio is None else int(trigger_gpio) + 1
    debug_plus_one = 0 if debug_toggle_gpio is None else int(debug_toggle_gpio) + 1
    if not 0 <= trigger_plus_one <= 255:
        raise ValueError("--trigger-gpio is out of range")
    if not 0 <= debug_plus_one <= 255:
        raise ValueError("--debug-toggle-gpio is out of range")
    value = mode_value | (edge_value << 2) | (trigger_channel << 4)
    index = (trigger_plus_one << 8) | debug_plus_one
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_GPIO_TRIGGER_START, value, index, None)


def ctrl_la_gpio_trigger_stop(dev):
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_GPIO_TRIGGER_STOP, 0, 0, None)


def ctrl_la_pack_bench(dev, pattern, iterations):
    raw = bytes(dev.ctrl_transfer(CTRL_IN, REQ_LA_PACK_BENCH,
                                  pattern & 0xFFFF, iterations & 0xFFFF,
                                  struct.calcsize(LA_PACK_BENCH_FMT)))
    values = struct.unpack(LA_PACK_BENCH_FMT, raw)
    if values[0] != LA_PACK_BENCH_MAGIC:
        raise RuntimeError("bad LA pack benchmark magic")
    keys = (
        "magic", "version", "pattern", "iterations", "raw_len",
        "ref_len", "direct_len", "lut_len",
        "direct_match", "lut_match", "lut_ready", "selected_impl",
        "lut_memory_bytes",
        "ref_avg_us", "ref_max_us",
        "direct_avg_us", "direct_max_us",
        "lut_avg_us", "lut_max_us",
        "direct_speedup_x1000", "lut_speedup_x1000", "last_error",
    )
    return dict(zip(keys, values))


def ctrl_la_rle_bench_config(dev, selector, value):
    if value < 0 or value > 0x0FFFFFFF:
        raise ValueError("RLE bench config value out of range")
    w_value = ((selector & 0x0F) << 12) | ((int(value) >> 16) & 0x0FFF)
    w_index = int(value) & 0xFFFF
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_RLE_BENCH_CONFIG, w_value, w_index, None)


def ctrl_la_rle_bench(dev, layout, scenario, timeout_ms=None):
    raw = bytes(dev.ctrl_transfer(CTRL_IN, REQ_LA_RLE_BENCH,
                                  layout & 0xFFFF, scenario & 0xFFFF,
                                  struct.calcsize(LA_RLE_BENCH_FMT),
                                  timeout_ms))
    values = struct.unpack(LA_RLE_BENCH_FMT, raw)
    if values[0] != LA_RLE_BENCH_MAGIC:
        raise RuntimeError("bad LA RLE benchmark magic")
    keys = (
        "magic", "version", "layout", "scenario", "iterations",
        "sample_rate_hz", "spi_clock_hz", "active_channels", "spi_lane_count",
        "spi_burst_bytes", "spi_gap_bits", "raw_len", "group_bytes",
        "samples_per_group", "sample_count", "bit_scrambler_input_bytes_per_sec",
        "active_raw_payload_bytes_per_sec", "block_interval_us", "block_rate_x1000",
        "raw_frame_len", "rle_frame_len", "rle_payload_len", "raw_payload_len",
        "compression_ratio_x1000", "encoded_bytes_per_sec", "rle_avg_us",
        "rle_max_us", "psram_write_avg_us", "psram_write_max_us",
        "total_avg_us", "total_max_us", "realtime_margin_x1000", "realtime_pass",
        "psram_buffer_bytes", "psram_bytes_written", "psram_write_wraps",
        "psram_checksum", "internal_alloc_bytes", "psram_alloc_ok",
        "useful_channel_count", "raw_fallback_channel_count",
        "useful_channel_mask", "raw_fallback_channel_mask", "total_run_count",
        "min_channel_runs", "max_channel_runs", "ch0_cs_runs", "ch1_sck_runs",
        "ch2_mosi_runs", "ch3_miso_runs", "channel_raw_len",
        "generation_us", "last_error",
        "codec_impl", "entropy_sample_units", "entropy_raw_channel_count",
        "entropy_raw_channel_mask", "unit_rle_channel_count",
        "unit_rle_channel_mask", "unit_rle_mixed_unit_count",
        "unit_rle_transition_count", "entropy_estimated_runs_max",
        "entropy_estimated_runs_min",
    )
    return dict(zip(keys, values))


def ctrl_la_word_rle_bench_config(dev, selector, value):
    if value < 0 or value > 0x0FFFFFFF:
        raise ValueError("word-RLE bench config value out of range")
    w_value = ((selector & 0x0F) << 12) | ((int(value) >> 16) & 0x0FFF)
    w_index = int(value) & 0xFFFF
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_WORD_RLE_BENCH_CONFIG, w_value, w_index, None)


def ctrl_la_word_rle_bench(dev, timeout_ms=None):
    raw = bytes(dev.ctrl_transfer(CTRL_IN, REQ_LA_WORD_RLE_BENCH,
                                  0, 0, struct.calcsize(LA_WORD_RLE_BENCH_FMT),
                                  timeout_ms))
    values = struct.unpack(LA_WORD_RLE_BENCH_FMT, raw)
    if values[0] != LA_WORD_RLE_BENCH_MAGIC:
        raise RuntimeError("bad LA word-RLE benchmark magic")
    keys = (
        "magic", "version", "data_width", "layout", "word_bits", "iterations",
        "sample_rate_hz", "active_channels", "group_bytes", "samples_per_group",
        "bytes_scanned", "payload_size", "bytes_observed", "descriptor_wrap_count",
        "edata_out_of_range_count", "group_count", "sample_count", "channel_bytes",
        "word_bytes", "word_count_per_channel", "total_words", "all_zero_words",
        "all_one_words", "mixed_words", "word_change_count", "total_run_count",
        "min_channel_runs", "max_channel_runs", "ch0_runs", "ch1_runs",
        "ch2_runs", "ch3_runs", "rle_channel_count", "raw_channel_count",
        "rle_channel_mask", "raw_channel_mask", "rle_payload_len",
        "raw_payload_len", "compression_ratio_x1000", "scan_avg_us",
        "scan_max_us", "scan_total_us", "scan_bytes_per_sec",
        "internal_chunk_bytes", "copy_avg_us", "copy_max_us", "copy_total_us",
        "copy_bytes_per_sec", "rle_only_avg_us", "rle_only_max_us",
        "rle_only_total_us", "rle_only_bytes_per_sec",
        "block_interval_us", "realtime_margin_x1000", "checksum", "last_error",
        "word_path_id", "transform_match", "transform_mismatch_index",
        "transform_expected", "transform_actual", "dma2d_descriptor_count",
        "dma2d_pbyte", "dma2d_mb_size",
        "frame_current_avg_us", "frame_current_max_us",
        "frame_current_total_us", "frame_exact_avg_us",
        "frame_exact_max_us", "frame_exact_total_us",
        "frame_exact_plan_avg_us", "frame_exact_plan_max_us",
        "frame_exact_emit_avg_us", "frame_exact_emit_max_us",
        "frame_current_len", "frame_exact_len",
        "frame_exact_speedup_x1000",
    )
    return dict(zip(keys, values))


def la_ep_in_bench_decode(raw):
    values = struct.unpack(LA_EP_IN_BENCH_FMT, raw)
    if values[0] != LA_EP_IN_BENCH_MAGIC:
        raise RuntimeError("bad LA EP IN benchmark magic")
    keys = (
        "magic", "version", "reserved", "active", "buffer_bytes", "block_bytes",
        "block_count", "synced_blocks", "sync_complete", "sync_error",
        "submit_count", "complete_count", "claim_fail_count", "xfer_fail_count",
        "stale_complete_count", "in_flight", "current_block", "ep_addr",
        "ep_count", "in_flight_mask", "last_error", "psram_free_before", "psram_largest_before",
        "psram_free_after_alloc", "psram_largest_after_alloc",
        "cache_sync_count", "cache_sync_avg_us", "cache_sync_max_us",
        "first_submit_us", "elapsed_us", "source_mode", "internal_alloc_ok",
        "reserved2", "ring_ready_blocks", "ring_free_blocks",
        "ring_syncing_blocks", "ring_inflight_blocks", "ring_wrap_count",
        "ring_resync_count", "bytes_submitted",
        "bytes_completed", "bytes_per_sec",
    )
    return dict(zip(keys, values))


def decode_la_ep_in_bench_block_header(raw):
    size = struct.calcsize(LA_EP_IN_BENCH_BLOCK_FMT)
    if len(raw) < size:
        raise RuntimeError("short LA EP IN benchmark block header")
    keys = (
        "magic", "version", "header_bytes", "sequence", "block_index",
        "block_bytes", "payload_bytes", "source_mode",
    )
    header = dict(zip(keys, struct.unpack_from(LA_EP_IN_BENCH_BLOCK_FMT, raw, 0)))
    if header["magic"] != LA_EP_IN_BENCH_BLOCK_MAGIC:
        raise RuntimeError(
            f"bad LA EP IN benchmark block magic: 0x{header['magic']:08x}")
    return header


def update_ep_in_sequence_stats(stats, ep, data, block_bytes):
    stats["chunk_reads"] += 1
    stats["chunk_bytes"] += len(data)
    buf = stats["buffers"].setdefault(ep, bytearray())
    buf.extend(data)
    while len(buf) >= block_bytes:
        if buf[:4] != LA_EP_IN_BENCH_BLOCK_MAGIC_BYTES:
            offset = buf.find(LA_EP_IN_BENCH_BLOCK_MAGIC_BYTES, 1)
            if offset < 0:
                drop = max(0, len(buf) - len(LA_EP_IN_BENCH_BLOCK_MAGIC_BYTES) + 1)
                if drop:
                    del buf[:drop]
                    stats["resync_bytes"] += drop
                break
            del buf[:offset]
            stats["resync_bytes"] += offset
            if len(buf) < block_bytes:
                break
        block = bytes(buf[:block_bytes])
        del buf[:block_bytes]
        stats["blocks"] += 1
        try:
            header = decode_la_ep_in_bench_block_header(block)
        except RuntimeError:
            stats["bad_headers"] += 1
            continue
        header_bytes = int(header["header_bytes"])
        payload_bytes = int(header["payload_bytes"])
        if (header_bytes != struct.calcsize(LA_EP_IN_BENCH_BLOCK_FMT) or
                int(header["block_bytes"]) != block_bytes or
                payload_bytes != block_bytes - header_bytes):
            stats["invalid_headers"] += 1
            continue
        sequence = int(header["sequence"])
        if sequence in stats["sequences"]:
            stats["duplicates"] += 1
        stats["sequences"].add(sequence)
        stats["by_ep"][ep] = stats["by_ep"].get(ep, 0) + 1
        stats["last_sequence"] = sequence


def finalize_ep_in_sequence_stats(stats):
    stats["pending_bytes"] = sum(len(buf) for buf in stats["buffers"].values())
    sequences = sorted(stats["sequences"])
    if not sequences:
        stats["first_sequence"] = None
        stats["last_sequence_sorted"] = None
        stats["missing_count"] = 0
        stats["sorted_sequence_errors"] = 0
        return
    stats["first_sequence"] = sequences[0]
    stats["last_sequence_sorted"] = sequences[-1]
    missing = 0
    errors = 0
    expected = 0
    for sequence in sequences:
        if sequence != expected:
            errors += 1
            if sequence > expected:
                missing += sequence - expected
            expected = sequence
        expected += 1
    stats["missing_count"] = missing
    stats["sorted_sequence_errors"] = errors


def ctrl_usb_dwc2_status(dev):
    raw = bytes(dev.ctrl_transfer(CTRL_IN, REQ_USB_DWC2_STATUS, 0, 0,
                                  struct.calcsize(USB_DWC2_STATUS_FMT)))
    values = struct.unpack(USB_DWC2_STATUS_FMT, raw)
    if values[0] != USB_DWC2_STATUS_MAGIC:
        raise RuntimeError("bad USB DWC2 status magic")
    keys = (
        "magic", "version", "reserved", "rhport", "speed", "base_addr",
        "gsnpsid", "ghwcfg2", "ghwcfg3", "ghwcfg4", "gahbcfg", "gusbcfg",
        "grxfsiz", "gdfifocfg", "dieptxf0",
        "dieptxf1", "dieptxf2", "dieptxf3", "dieptxf4",
        "dieptxf5", "dieptxf6", "dieptxf7", "dieptxf8",
        "dsts", "daint", "daintmsk", "diepmsk", "diepempmsk",
        "gintsts", "gintmsk",
        "ep5_ctl", "ep5_int", "ep5_tsiz", "ep5_dma", "ep5_dtxfsts",
        "ep6_ctl", "ep6_int", "ep6_tsiz", "ep6_dma", "ep6_dtxfsts",
    )
    return dict(zip(keys, values))


def print_usb_dwc2_status(status):
    def fifo_tuple(value):
        return (value & 0xFFFF, (value >> 16) & 0xFFFF)

    print(
        "dwc2:",
        f"rhport={status['rhport']}",
        f"speed={status['speed']}",
        f"base=0x{status['base_addr']:08x}",
        f"gsnpsid=0x{status['gsnpsid']:08x}",
        f"ghwcfg2=0x{status['ghwcfg2']:08x}",
        f"ghwcfg3=0x{status['ghwcfg3']:08x}",
        f"ghwcfg4=0x{status['ghwcfg4']:08x}",
    )
    print(
        "global:",
        f"gahbcfg=0x{status['gahbcfg']:08x}",
        f"gusbcfg=0x{status['gusbcfg']:08x}",
        f"gintsts=0x{status['gintsts']:08x}",
        f"gintmsk=0x{status['gintmsk']:08x}",
        f"dsts=0x{status['dsts']:08x}",
        f"daint=0x{status['daint']:08x}",
        f"daintmsk=0x{status['daintmsk']:08x}",
        f"diepmsk=0x{status['diepmsk']:08x}",
        f"diepempmsk=0x{status['diepempmsk']:08x}",
    )
    start, depth = fifo_tuple(status["grxfsiz"])
    print(f"rx_fifo: grxfsiz=0x{status['grxfsiz']:08x} words={status['grxfsiz']}")
    start, depth = fifo_tuple(status["dieptxf0"])
    print(f"tx_fifo0: start={start} words={depth} raw=0x{status['dieptxf0']:08x}")
    for ep in range(1, 9):
        raw = status[f"dieptxf{ep}"]
        start, depth = fifo_tuple(raw)
        print(f"tx_fifo{ep}: start={start} words={depth} raw=0x{raw:08x}")
    for ep in (5, 6):
        print(
            f"ep{ep}:",
            f"ctl=0x{status[f'ep{ep}_ctl']:08x}",
            f"int=0x{status[f'ep{ep}_int']:08x}",
            f"tsiz=0x{status[f'ep{ep}_tsiz']:08x}",
            f"dma=0x{status[f'ep{ep}_dma']:08x}",
            f"dtxfsts=0x{status[f'ep{ep}_dtxfsts']:08x}",
        )


def ctrl_la_ep_in_bench_config(dev, selector, value):
    if value < 0 or value > 0x0FFFFFFF:
        raise ValueError("LA EP IN bench config value out of range")
    w_value = ((selector & 0x0F) << 12) | ((int(value) >> 16) & 0x0FFF)
    w_index = int(value) & 0xFFFF
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_EP_IN_BENCH_CONFIG, w_value, w_index, None)


def ctrl_la_ep_in_bench_start(dev):
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_EP_IN_BENCH_START, 0, 0, None)


def ctrl_la_ep_in_bench_stop(dev):
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_EP_IN_BENCH_STOP, 0, 0, None)


def ctrl_la_ep_in_bench_status(dev, timeout_ms=None):
    raw = bytes(dev.ctrl_transfer(CTRL_IN, REQ_LA_EP_IN_BENCH_STATUS,
                                  0, 0, struct.calcsize(LA_EP_IN_BENCH_FMT),
                                  timeout_ms))
    return la_ep_in_bench_decode(raw)


def ctrl_la_prle_bench_config(dev, selector, value):
    if value < 0 or value > 0x0FFFFFFF:
        raise ValueError("PRLE bench config value out of range")
    w_value = ((selector & 0x0F) << 12) | ((int(value) >> 16) & 0x0FFF)
    w_index = int(value) & 0xFFFF
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_PRLE_BENCH_CONFIG, w_value, w_index, None)


def ctrl_la_prle_bench_start(dev, sample_rate_hz, timeout_ms=None):
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_PRLE_BENCH_START,
                      (sample_rate_hz >> 16) & 0xFFFF,
                      sample_rate_hz & 0xFFFF, None, timeout_ms)


def ctrl_la_prle_bench_stop(dev):
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_PRLE_BENCH_STOP, 0, 0, None)


def ctrl_la_prle_bench_status(dev, timeout_ms=None):
    raw = bytes(dev.ctrl_transfer(CTRL_IN, REQ_LA_PRLE_BENCH_STATUS,
                                  0, 0, struct.calcsize(LA_PRLE_BENCH_FMT),
                                  timeout_ms))
    values = struct.unpack(LA_PRLE_BENCH_FMT, raw)
    if values[0] != LA_PRLE_BENCH_MAGIC:
        raise RuntimeError("bad LA PARLIO RLE PSRAM benchmark magic")
    return dict(zip(LA_PRLE_BENCH_KEYS, values))


def ctrl_la_prle_channel_map(dev, timeout_ms=None):
    size = struct.calcsize(LA_PRLE_CHANNEL_MAP_FMT)
    raw = bytes(dev.ctrl_transfer(CTRL_IN, REQ_LA_PRLE_CHANNEL_MAP,
                                  0, 0, size, timeout_ms))
    values = struct.unpack(LA_PRLE_CHANNEL_MAP_FMT, raw)
    if values[0] != LA_PRLE_CHANNEL_MAP_MAGIC:
        raise RuntimeError("bad LA PRLE channel map magic")
    base = len(LA_PRLE_CHANNEL_MAP_KEYS)
    out = dict(zip(LA_PRLE_CHANNEL_MAP_KEYS, values[:base]))
    out["logical_to_physical"] = list(values[base:base + 16])
    out["physical_to_logical"] = list(values[base + 16:base + 32])
    return out


def ctrl_la_prle_bench_read(dev, offset, length, timeout_ms=None):
    out = bytearray()
    pos = int(offset)
    remaining = int(length)
    while remaining > 0:
        chunk = min(remaining, 1024)
        raw = bytes(dev.ctrl_transfer(
            CTRL_IN, REQ_LA_PRLE_BENCH_READ,
            (pos >> 16) & 0xFFFF, pos & 0xFFFF,
            chunk, timeout_ms))
        if not raw:
            break
        out.extend(raw)
        pos += len(raw)
        remaining -= len(raw)
        if len(raw) < chunk:
            break
    return bytes(out)


def prle_active_pair_count(active_channels):
    return max(1, min(8, (int(active_channels) + 1) // 2))


def parse_prle_pair_policy(args, active_channels):
    active_pairs = prle_active_pair_count(active_channels)
    raw_mask = 0
    policy = (getattr(args, "pair_policy", "") or "").strip()
    raw_pairs = (getattr(args, "raw_pairs", "") or "").strip()
    if policy:
        tokens = [token.strip().lower() for token in policy.split(",")]
        if len(tokens) > active_pairs:
            raise SystemExit(
                f"--pair-policy has {len(tokens)} entries, but only {active_pairs} pairs are active"
            )
        for pair, token in enumerate(tokens):
            if token in ("raw", "r"):
                raw_mask |= 1 << pair
            elif token in ("mix", "m"):
                raw_mask &= ~(1 << pair)
            elif token:
                raise SystemExit("--pair-policy entries must be mix or raw")
    if raw_pairs:
        for token in raw_pairs.split(","):
            token = token.strip()
            if not token:
                continue
            try:
                pair = int(token, 0)
            except ValueError as exc:
                raise SystemExit(f"invalid --raw-pairs entry: {token!r}") from exc
            if pair < 0 or pair >= active_pairs:
                raise SystemExit(f"--raw-pairs entry {pair} outside active pair range 0..{active_pairs - 1}")
            raw_mask |= 1 << pair
    all_mask = (1 << active_pairs) - 1
    return raw_mask & all_mask


def prle_parse_channel_mask(value, active_channels):
    value = (value or "").strip()
    if not value:
        return 0
    if "," not in value and value.lower().startswith("0x"):
        mask = int(value, 0)
    else:
        mask = 0
        for token in value.split(","):
            token = token.strip()
            if not token:
                continue
            try:
                ch = int(token, 0)
            except ValueError as exc:
                raise SystemExit(f"invalid --raw-channels entry: {token!r}") from exc
            if ch < 0 or ch >= active_channels or ch >= 16:
                raise SystemExit(
                    f"--raw-channels entry {ch} outside active physical channel range 0..{active_channels - 1}"
                )
            mask |= 1 << ch
    active_mask = (1 << max(0, min(active_channels, 16))) - 1
    return mask & active_mask


def prle_parse_physical_channel_mask(value, *, name, default_mask=0):
    value = (value or "").strip()
    if not value:
        return int(default_mask) & 0xFFFF
    if value.lower().startswith("0x"):
        return int(value, 0) & 0xFFFF
    mask = 0
    for token in value.split(","):
        token = token.strip()
        if not token:
            continue
        try:
            ch = int(token, 0)
        except ValueError as exc:
            raise SystemExit(f"invalid {name} entry: {token!r}") from exc
        if ch < 0 or ch >= 16:
            raise SystemExit(f"{name} entry {ch} outside physical D0..D15")
        mask |= 1 << ch
    return mask & 0xFFFF


def prle_default_enabled_mask(active_channels):
    active_channels = max(0, min(int(active_channels), 16))
    return (1 << active_channels) - 1 if active_channels else 0


def prle_channel_policy_requested(args):
    return bool((getattr(args, "raw_channels", "") or "").strip() or
                (getattr(args, "enabled_channels", "") or "").strip())


def prle_physical_channel_policy(args, active_channels):
    active_channels = max(2, min(int(active_channels), 16))
    enabled_mask = prle_parse_physical_channel_mask(
        getattr(args, "enabled_channels", ""),
        name="--enabled-channels",
        default_mask=prle_default_enabled_mask(active_channels),
    )
    if enabled_mask == 0:
        raise SystemExit("--enabled-channels resolved to an empty channel set")
    raw_channel_mask = prle_parse_physical_channel_mask(
        getattr(args, "raw_channels", ""),
        name="--raw-channels",
        default_mask=0,
    ) & enabled_mask
    return {
        "enabled_channel_mask": enabled_mask,
        "raw_channel_mask": raw_channel_mask,
    }


def prle_pair_policy_text(raw_mask, active_channels):
    active_pairs = prle_active_pair_count(active_channels)
    parts = []
    for pair in range(active_pairs):
        parts.append(f"{pair}:{'raw' if raw_mask & (1 << pair) else 'mix'}")
    return ",".join(parts)


def prle_pair_policy_tokens(raw_mask, active_channels):
    active_pairs = prle_active_pair_count(active_channels)
    return ",".join(
        "raw" if raw_mask & (1 << pair) else "mix"
        for pair in range(active_pairs)
    )


def prle_pair_policy_mix_pair_count(raw_mask, active_channels):
    active_pairs = prle_active_pair_count(active_channels)
    all_mask = (1 << active_pairs) - 1
    return ((~raw_mask) & all_mask).bit_count()


def prle_pair_policy_40m_tier(sample_rate_hz, raw_mask, active_channels):
    if int(sample_rate_hz) < LA_PRLE_40M_REFERENCE_SAMPLE_RATE_HZ:
        return None
    mix_pairs = prle_pair_policy_mix_pair_count(raw_mask, active_channels)
    if mix_pairs == 0:
        tier = "raw-only"
    elif mix_pairs <= LA_PRLE_40M_MIX_RECOMMENDED_PAIRS:
        tier = "recommended"
    elif mix_pairs <= LA_PRLE_40M_MIX_LOW_MARGIN_PAIRS:
        tier = "low-margin"
    else:
        tier = "risky"
    return {
        "tier": tier,
        "mix_pairs": mix_pairs,
        "raw_pairs": prle_active_pair_count(active_channels) - mix_pairs,
        "recommended_pairs": LA_PRLE_40M_MIX_RECOMMENDED_PAIRS,
        "low_margin_pairs": LA_PRLE_40M_MIX_LOW_MARGIN_PAIRS,
    }


def print_prle_pair_policy_guidance(sample_rate_hz, raw_mask, active_channels,
                                    *, context):
    tier = prle_pair_policy_40m_tier(sample_rate_hz, raw_mask, active_channels)
    if tier is None:
        return
    active_pairs = prle_active_pair_count(active_channels)
    print(
        "prle-policy-40m:",
        f"context={context}",
        f"tier={tier['tier']}",
        f"active_channels={active_channels}",
        f"active_pairs={active_pairs}",
        f"mix_pairs={tier['mix_pairs']}",
        f"raw_pairs={active_pairs - tier['mix_pairs']}",
        f"recommended_mix_pairs<={tier['recommended_pairs']}",
        f"low_margin_mix_pairs<={tier['low_margin_pairs']}",
        "guidance='40MSps MIX: <=10ch/5pairs recommended, 12ch/6pairs low-margin, >=14ch/7pairs risky; force high-activity physical channels RAW, which applies at pair granularity, or lower sample rate.'",
    )


def prle_user_pair_policy_requested(args):
    return bool(prle_channel_policy_requested(args) or
                (getattr(args, "pair_policy", "") or "").strip() or
                (getattr(args, "raw_pairs", "") or "").strip())


def prle_product_pair_policy_decision(args, active_channels=None):
    active_channels = max(2, min(int(active_channels or args.active_channels), 16))
    active_pairs = prle_active_pair_count(active_channels)
    all_mask = (1 << active_pairs) - 1
    sample_rate_hz = int(args.sample_rate_hz)
    channel_rate = sample_rate_hz * active_channels
    user_policy = prle_user_pair_policy_requested(args)
    if user_policy:
        if prle_channel_policy_requested(args):
            channel_policy = prle_physical_channel_policy(args, active_channels)
            raw_mask = 0
            raw_channel_mask = channel_policy["raw_channel_mask"]
            enabled_channel_mask = channel_policy["enabled_channel_mask"]
            reason = "user-physical-channel-policy"
        else:
            raw_mask = parse_prle_pair_policy(args, active_channels)
            raw_channel_mask = 0
            enabled_channel_mask = prle_default_enabled_mask(active_channels)
            reason = "user-pair-policy"
        return {
            "user_policy": True,
            "mix_default_allowed": None,
            "reason": reason,
            "raw_mask": raw_mask,
            "mix_mask": all_mask & ~raw_mask,
            "raw_channel_mask": raw_channel_mask,
            "enabled_channel_mask": enabled_channel_mask,
            "active_channels": active_channels,
            "active_pairs": active_pairs,
            "sample_rate_hz": sample_rate_hz,
            "channel_rate": channel_rate,
            "safe_max_sample_rate_hz": LA_PRLE_MIX_SAFE_MAX_SAMPLE_RATE_HZ,
            "safe_channel_rate": LA_PRLE_MIX_SAFE_CHANNEL_RATE,
            "safe_margin_x1000": LA_PRLE_MIX_SAFE_MARGIN_X1000,
        }

    mix_allowed = (
        sample_rate_hz <= LA_PRLE_MIX_SAFE_MAX_SAMPLE_RATE_HZ and
        channel_rate <= LA_PRLE_MIX_SAFE_CHANNEL_RATE
    )
    raw_mask = 0 if mix_allowed else all_mask
    return {
        "user_policy": False,
        "mix_default_allowed": mix_allowed,
        "reason": (
            "default-mix-with-margin"
            if mix_allowed else
            "default-raw-outside-mix-margin"
        ),
        "raw_mask": raw_mask,
        "mix_mask": all_mask & ~raw_mask,
        "raw_channel_mask": 0,
        "enabled_channel_mask": prle_default_enabled_mask(active_channels),
        "active_channels": active_channels,
        "active_pairs": active_pairs,
        "sample_rate_hz": sample_rate_hz,
        "channel_rate": channel_rate,
        "safe_max_sample_rate_hz": LA_PRLE_MIX_SAFE_MAX_SAMPLE_RATE_HZ,
        "safe_channel_rate": LA_PRLE_MIX_SAFE_CHANNEL_RATE,
        "safe_margin_x1000": LA_PRLE_MIX_SAFE_MARGIN_X1000,
    }


def apply_prle_product_pair_policy(args, active_channels=None):
    decision = prle_product_pair_policy_decision(args, active_channels)
    if not decision["user_policy"]:
        args.pair_policy = prle_pair_policy_tokens(
            decision["raw_mask"], decision["active_channels"])
        args.raw_pairs = ""
        args.raw_channels = ""
    return decision


def la_product_storage_bytes(args):
    return max(8192, int(getattr(args, "product_storage_bytes",
                                 LA_PRODUCT_DEFAULT_STORAGE_BYTES)))


def la_product_artifact_base(args):
    stamp = time.strftime("%Y%m%d_%H%M%S")
    name = getattr(args, "capture_name", None) or (
        f"hb_la_{int(args.sample_rate_hz) // 1000}k_{stamp}")
    out_dir = getattr(args, "hbview_output_dir", None) or "capture"
    return os.path.join(out_dir, name)


def ensure_la_product_artifacts(args):
    if getattr(args, "no_product_artifacts", False):
        return
    base = la_product_artifact_base(args)
    if not getattr(args, "summary_json", None):
        args.summary_json = f"{base}.json"
    if not getattr(args, "prle_output", None):
        args.prle_output = f"{base}.prle"
    if not getattr(args, "sr_output", None):
        args.sr_output = f"{base}.sr"
    print(
        "product-artifacts:",
        f"summary={args.summary_json}",
        f"prle={args.prle_output}",
        f"sr={args.sr_output}",
        f"dsl={os.path.splitext(args.sr_output)[0] + '.dsl' if args.sr_output else ''}",
    )


def la_capture_config_summary(args, pair_policy=None):
    active_channels = max(2, min(int(getattr(args, "active_channels", 16)), 16))
    raw_mask = 0
    mix_mask = 0
    enabled_channel_mask = prle_default_enabled_mask(active_channels)
    if pair_policy:
        raw_mask = int(pair_policy.get("raw_mask") or 0)
        mix_mask = int(pair_policy.get("mix_mask") or 0)
        raw_channel_mask = int(pair_policy.get("raw_channel_mask") or 0)
        enabled_channel_mask = int(pair_policy.get("enabled_channel_mask") or enabled_channel_mask)
    else:
        if prle_channel_policy_requested(args):
            channel_policy = prle_physical_channel_policy(args, active_channels)
            enabled_channel_mask = channel_policy["enabled_channel_mask"]
            raw_channel_mask = channel_policy["raw_channel_mask"]
        else:
            raw_mask = parse_prle_pair_policy(args, active_channels)
            all_mask = (1 << prle_active_pair_count(active_channels)) - 1
            mix_mask = all_mask & ~raw_mask
            raw_channel_mask = 0
    return {
        "sample_rate_hz": int(getattr(args, "sample_rate_hz", 0) or 0),
        "seconds": float(getattr(args, "seconds", 0.0) or 0.0),
        "active_channels": active_channels,
        "active_pairs": prle_active_pair_count(active_channels),
        "target_bytes": int(getattr(args, "target_bytes", 0) or 0),
        "product_storage_bytes": la_product_storage_bytes(args),
        "rx_clock": getattr(args, "rx_clock", "internal"),
        "rx_clk_gpio": int(getattr(args, "rx_clk_gpio", 0) or 0),
        "rx_sample_edge": getattr(args, "rx_sample_edge", ""),
        "trigger": getattr(args, "trigger", "none"),
        "trigger_channel": int(getattr(args, "trigger_channel", 0) or 0),
        "edge": getattr(args, "edge", ""),
        "pre_samples": int(getattr(args, "pre_samples", 0) or 0),
        "post_samples": int(getattr(args, "post_samples", 0) or 0),
        "pair_policy": {
            "raw_mask": raw_mask,
            "mix_mask": mix_mask,
            "enabled_channel_mask": enabled_channel_mask,
            "raw_channel_mask": raw_channel_mask,
            "text": (
                "pending-device-resolve"
                if prle_channel_policy_requested(args) and not pair_policy
                else prle_pair_policy_text(raw_mask, active_channels)
            ),
            "tokens": (
                ""
                if prle_channel_policy_requested(args) and not pair_policy
                else prle_pair_policy_tokens(raw_mask, active_channels)
            ),
            "tier_40m": None if prle_channel_policy_requested(args) and not pair_policy else prle_pair_policy_40m_tier(
                int(getattr(args, "sample_rate_hz", 0) or 0),
                raw_mask,
                active_channels,
            ),
        },
        "outputs": {
            "summary_json": getattr(args, "summary_json", "") or "",
            "raw_output": getattr(args, "output", "") or "",
            "prle_output": getattr(args, "prle_output", "") or "",
            "sr_output": getattr(args, "sr_output", "") or "",
            "dsl_output": (
                os.path.splitext(getattr(args, "sr_output", "") or "")[0] + ".dsl"
                if getattr(args, "sr_output", "") else ""
            ),
        },
    }


def ctrl_la_prle_stream_start(dev, ep_count, timeout_ms=None, fake_complete=False):
    value = int(ep_count) & 0x0003
    if fake_complete:
        value |= 0x8000
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_PRLE_STREAM_START,
                      value, 0, None, timeout_ms)


def ctrl_la_prle_stream_stop(dev, timeout_ms=None):
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_PRLE_STREAM_STOP, 0, 0, None, timeout_ms)


def ctrl_la_prle_bench_status_libusb1(handle, timeout_ms=None):
    raw = bytes(handle.controlRead(
        CTRL_IN, REQ_LA_PRLE_BENCH_STATUS, 0, 0,
        struct.calcsize(LA_PRLE_BENCH_FMT), timeout=timeout_ms))
    values = struct.unpack(LA_PRLE_BENCH_FMT, raw)
    if values[0] != LA_PRLE_BENCH_MAGIC:
        raise RuntimeError("bad LA PARLIO RLE PSRAM benchmark magic")
    return dict(zip(LA_PRLE_BENCH_KEYS, values))


def ctrl_la_prle_bench_stop_libusb1(handle, timeout_ms=None):
    handle.controlWrite(CTRL_OUT, REQ_LA_PRLE_BENCH_STOP, 0, 0, b"",
                        timeout=timeout_ms)


def ctrl_la_prle_stream_start_libusb1(handle, ep_count, timeout_ms=None,
                                      fake_complete=False):
    value = int(ep_count) & 0x0003
    if fake_complete:
        value |= 0x8000
    handle.controlWrite(CTRL_OUT, REQ_LA_PRLE_STREAM_START, value, 0, b"",
                        timeout=timeout_ms)


def ctrl_la_prle_stream_stop_libusb1(handle, timeout_ms=None):
    handle.controlWrite(CTRL_OUT, REQ_LA_PRLE_STREAM_STOP, 0, 0, b"",
                        timeout=timeout_ms)


def read_prle_usb_stream_once(dev, endpoints, chunk_size, timeout_ms):
    chunks = []
    for ep in endpoints:
        try:
            data = usb_bulk_read_direct(dev, ep, INTERFACE_LA, chunk_size, timeout_ms)
        except usb.core.USBTimeoutError:
            continue
        except usb.core.USBError as exc:
            if getattr(exc, "errno", None) == 2:
                continue
            raise
        if data:
            chunks.append((ep, data))
    return chunks


def drain_prle_usb_stream(dev, endpoints, chunk_size, timeout_ms, max_reads=512,
                          empty_rounds=2):
    drained_bytes = 0
    drained_reads = 0
    empty_passes = 0
    read_timeout_ms = max(1, min(int(timeout_ms), 10))
    while drained_reads < max_reads and empty_passes < empty_rounds:
        got_data = False
        for ep in endpoints:
            if drained_reads >= max_reads:
                break
            try:
                data = usb_bulk_read_direct(dev, ep, INTERFACE_LA,
                                            chunk_size, read_timeout_ms)
            except usb.core.USBTimeoutError:
                continue
            except usb.core.USBError as exc:
                if getattr(exc, "errno", None) == 2:
                    continue
                raise
            if data:
                drained_reads += 1
                drained_bytes += len(data)
                got_data = True
        if got_data:
            empty_passes = 0
        else:
            empty_passes += 1
    return drained_reads, drained_bytes


def update_prle_stream_block_stats(stats, ep, data):
    stats["bytes"] += len(data)
    stats["by_ep"][ep] = stats["by_ep"].get(ep, 0) + len(data)
    header_size = struct.calcsize(LA_PRLE_BLOCK_HEADER_FMT)
    if len(data) < header_size:
        stats["bad_headers"] += 1
        return
    try:
        header = decode_la_prle_block_header(data[:header_size])
    except RuntimeError:
        stats["bad_headers"] += 1
        return
    header_bytes = int(header["header_bytes"])
    block_bytes = int(header["block_bytes"])
    payload_bytes = int(header["payload_bytes"])
    logical_len = header_bytes + payload_bytes
    if (header_bytes < header_size or block_bytes < header_bytes or
            payload_bytes > block_bytes - header_bytes):
        stats["invalid_payload_lengths"] += 1
        return
    if logical_len > len(data):
        stats["payload_short_blocks"] += 1
        return
    if len(data) > logical_len:
        stats["payload_extra_bytes"] += len(data) - logical_len
    stats["payload_complete_blocks"] += 1
    sequence = header["sequence"]
    if stats.get("require_sequence_zero") and not stats.get("sequence_started"):
        if sequence != 0:
            stats["stale_initial_sequences"] += 1
            return
        stats["sequence_started"] = True
    elif not stats.get("sequence_started"):
        stats["sequence_started"] = True
    if (stats["last_sequence"] is not None and
            sequence > stats["last_sequence"] + stats["stale_future_sequence_gap"]):
        stats["stale_future_sequences"] += 1
        return
    if stats["last_sequence"] is not None and sequence != stats["last_sequence"] + 1:
        stats["sequence_errors"] += 1
    stats["last_sequence"] = sequence
    stats["blocks"] += 1
    stats["payload_bytes"] += payload_bytes
    if sequence in stats.setdefault("sequences", set()):
        stats["duplicate_sequences"] += 1
    stats["sequences"].add(sequence)
    if stats.get("capture_blocks"):
        stats["blocks_by_sequence"][sequence] = bytes(data[:logical_len])


def update_prle_stream_stats(stats, ep, data):
    if not stats.get("reassemble_blocks"):
        stats["reads"] += 1
        update_prle_stream_block_stats(stats, ep, data)
        return
    stats["chunk_reads"] = stats.get("chunk_reads", 0) + 1
    stats["chunk_bytes"] = stats.get("chunk_bytes", 0) + len(data)
    buffers = stats.setdefault("reassembly_by_ep", {})
    buf = buffers.setdefault(ep, bytearray())
    buf.extend(data)
    header_size = struct.calcsize(LA_PRLE_BLOCK_HEADER_FMT)
    magic = struct.pack("<I", LA_PRLE_BLOCK_HEADER_MAGIC)
    while len(buf) >= header_size:
        if buf[:4] != magic:
            next_magic = buf.find(magic, 1)
            if next_magic < 0:
                drop = max(0, len(buf) - (len(magic) - 1))
                if drop:
                    examples = stats.setdefault("bad_header_examples", [])
                    if len(examples) < 8:
                        examples.append({
                            "ep": ep,
                            "reason": "no_magic",
                            "drop": drop,
                            "len": len(buf),
                            "prefix": bytes(buf[:16]).hex(),
                        })
                    del buf[:drop]
                    stats["bad_headers"] += 1
                    stats["resync_bytes"] = stats.get("resync_bytes", 0) + drop
                break
            examples = stats.setdefault("bad_header_examples", [])
            if len(examples) < 8:
                examples.append({
                    "ep": ep,
                    "reason": "resync",
                    "drop": next_magic,
                    "len": len(buf),
                    "prefix": bytes(buf[:16]).hex(),
                    "next_prefix": bytes(buf[next_magic:next_magic + 16]).hex(),
                })
            del buf[:next_magic]
            stats["bad_headers"] += 1
            stats["resync_bytes"] = stats.get("resync_bytes", 0) + next_magic
            if len(buf) < header_size:
                break
        try:
            header = decode_la_prle_block_header(buf[:header_size])
        except RuntimeError:
            del buf[0]
            stats["bad_headers"] += 1
            continue
        header_bytes = int(header["header_bytes"])
        block_bytes = int(header["block_bytes"])
        payload_bytes = int(header["payload_bytes"])
        logical_len = header_bytes + payload_bytes
        if (header_bytes < header_size or block_bytes < header_bytes or
                payload_bytes > block_bytes - header_bytes or logical_len <= 0):
            del buf[0]
            stats["invalid_payload_lengths"] += 1
            continue
        if len(buf) < logical_len:
            break
        block = bytes(buf[:logical_len])
        del buf[:logical_len]
        stats["reads"] += 1
        update_prle_stream_block_stats(stats, ep, block)
        while buf and buf[0] == 0:
            if len(buf) >= len(magic) and buf[:4] == magic:
                break
            del buf[0]


def finalize_prle_stream_stats(stats):
    if stats.get("reassemble_blocks"):
        buffers = stats.get("reassembly_by_ep", {})
        for ep in list(buffers):
            update_prle_stream_stats(stats, ep, b"")
        stats["reassembly_pending_bytes"] = sum(len(buf) for buf in buffers.values())
    sequences = sorted(stats.get("sequences", set()))
    if not sequences:
        stats["sorted_sequence_errors"] = 0
        stats["missing_sequences"] = 0
        return
    errors = 0
    missing = 0
    missing_examples = []
    expected = 0 if stats.get("expect_sequence_zero") else sequences[0]
    for sequence in sequences:
        if sequence != expected:
            errors += 1
            if sequence > expected:
                missing += sequence - expected
                if len(missing_examples) < 32:
                    missing_examples.extend(
                        range(expected, min(sequence, expected + 32 - len(missing_examples)))
                    )
            expected = sequence
        expected += 1
    stats["sorted_sequence_errors"] = errors
    stats["missing_sequences"] = missing
    stats["missing_sequence_examples"] = missing_examples


class PrleAsyncStreamReader:
    def __init__(self, endpoints, chunk_size, timeout_ms, async_depth, stats):
        if usb1 is None:
            raise RuntimeError("PRLE async stream requires python-libusb1: python -m pip install libusb1")
        self.endpoints = endpoints
        self.chunk_size = int(chunk_size)
        self.timeout_ms = int(timeout_ms)
        self.async_depth = int(async_depth)
        self.stats = stats
        self.context = usb1.USBContext()
        self.handle = None
        self.transfers = []
        self.stop_requested = False
        self.errors = {}
        self.timeouts = 0
        self.completed = 0
        self.completed_by_ep = {ep: 0 for ep in endpoints}
        self.pending_high_watermark = 0
        self.transfer_meta = {}
        self.next_submit_order = {ep: 0 for ep in endpoints}
        self.next_deliver_order = {ep: 0 for ep in endpoints}
        self.completed_ordered = {ep: {} for ep in endpoints}
        self.ordered_high_watermark = 0

    def _submit_transfer(self, transfer, endpoint):
        order = self.next_submit_order.get(endpoint, 0)
        self.next_submit_order[endpoint] = order + 1
        self.transfer_meta[id(transfer)] = (endpoint, order)
        transfer.submit()

    def start(self):
        self.handle = self.context.openByVendorIDAndProductID(VID, PID)
        if self.handle is None:
            raise RuntimeError(f"device {VID:04x}:{PID:04x} not found")
        try:
            self.handle.setConfiguration(1)
        except usb1.USBError:
            pass
        self.handle.claimInterface(INTERFACE_LA)
        for endpoint in self.endpoints:
            for _ in range(self.async_depth):
                transfer = self.handle.getTransfer()
                transfer.setBulk(endpoint, self.chunk_size,
                                 callback=self._on_complete,
                                 timeout=self.timeout_ms)
                self._submit_transfer(transfer, endpoint)
                self.transfers.append(transfer)

    def _on_complete(self, transfer):
        status = transfer.getStatus()
        endpoint, order = self.transfer_meta.pop(
            id(transfer), (transfer.getEndpoint(), None))
        if status == usb1.TRANSFER_COMPLETED:
            actual = transfer.getActualLength()
            self.completed += 1
            self.completed_by_ep[endpoint] = self.completed_by_ep.get(endpoint, 0) + 1
            if order is not None:
                self.completed_ordered.setdefault(endpoint, {})[order] = (
                    bytes(transfer.getBuffer()[:actual]) if actual else b"")
                depth = len(self.completed_ordered[endpoint])
                if depth > self.ordered_high_watermark:
                    self.ordered_high_watermark = depth
            if not self.stop_requested:
                self._submit_transfer(transfer, endpoint)
        elif status == usb1.TRANSFER_TIMED_OUT:
            self.timeouts += 1
            if order is not None:
                self.completed_ordered.setdefault(endpoint, {})[order] = b""
                depth = len(self.completed_ordered[endpoint])
                if depth > self.ordered_high_watermark:
                    self.ordered_high_watermark = depth
            if not self.stop_requested:
                self._submit_transfer(transfer, endpoint)
        elif status in (usb1.TRANSFER_CANCELLED, usb1.TRANSFER_NO_DEVICE):
            self.stop_requested = True
        else:
            self.errors[status] = self.errors.get(status, 0) + 1
            self.stop_requested = True

    def drain_pending(self, max_items=None):
        count = 0
        made_progress = True
        while made_progress and (max_items is None or count < max_items):
            made_progress = False
            for endpoint in self.endpoints:
                expected = self.next_deliver_order.get(endpoint, 0)
                ordered = self.completed_ordered.setdefault(endpoint, {})
                while expected in ordered and (max_items is None or count < max_items):
                    data = ordered.pop(expected)
                    expected += 1
                    if data:
                        update_prle_stream_stats(self.stats, endpoint, data)
                    count += 1
                    made_progress = True
                self.next_deliver_order[endpoint] = expected
        return count

    def pump_until(self, deadline, parse=True):
        while time.monotonic() < deadline and not self.stop_requested:
            self.context.handleEventsTimeout(0.001)
            if parse:
                self.drain_pending()
        if parse:
            self.drain_pending()

    def close(self):
        self.stop_requested = True
        for transfer in self.transfers:
            if transfer.isSubmitted():
                try:
                    transfer.cancel()
                except usb1.USBError:
                    pass
        while any(transfer.isSubmitted() for transfer in self.transfers):
            self.context.handleEventsTimeout(0.01)
            self.drain_pending()
        self.drain_pending()
        if self.handle is not None:
            try:
                self.handle.releaseInterface(INTERFACE_LA)
            except usb1.USBError:
                pass
            self.handle.close()
            self.handle = None
        self.context.close()
        self.stats["async_completed"] = self.completed
        self.stats["async_completed_by_ep"] = dict(self.completed_by_ep)
        self.stats["async_errors"] = dict(self.errors)
        self.stats["async_timeouts"] = self.timeouts
        self.stats["async_pending_high_watermark"] = self.pending_high_watermark
        self.stats["async_ordered_high_watermark"] = self.ordered_high_watermark


class PrleThreadedStreamReader:
    def __init__(self, endpoints, chunk_size, timeout_ms, async_depth, stats):
        if usb1 is None:
            raise RuntimeError("PRLE threaded stream requires python-libusb1: python -m pip install libusb1")
        self.endpoints = endpoints
        self.chunk_size = int(chunk_size)
        self.timeout_ms = int(timeout_ms)
        self.async_depth = int(async_depth)
        self.stats = stats
        self.context = usb1.USBContext()
        self.handle = None
        self.threads = []
        self.stop_event = threading.Event()
        self.queue = queue.SimpleQueue()
        self.errors = {}
        self.timeouts = 0
        self.completed = 0
        self.completed_by_ep = {ep: 0 for ep in endpoints}

    def start(self):
        self.handle = self.context.openByVendorIDAndProductID(VID, PID)
        if self.handle is None:
            raise RuntimeError(f"device {VID:04x}:{PID:04x} not found")
        try:
            self.handle.setConfiguration(1)
        except usb1.USBError:
            pass
        self.handle.claimInterface(INTERFACE_LA)
        for endpoint in self.endpoints:
            thread = threading.Thread(
                target=self._reader_thread, args=(endpoint,),
                name=f"prle-ep{endpoint:02x}", daemon=True)
            thread.start()
            self.threads.append(thread)

    def _reader_thread(self, endpoint):
        while not self.stop_event.is_set():
            try:
                data = self.handle.bulkRead(endpoint, self.chunk_size,
                                            timeout=self.timeout_ms)
            except usb1.USBErrorTimeout:
                self.timeouts += 1
                continue
            except usb1.USBErrorNoDevice:
                self.stop_event.set()
                break
            except usb1.USBError as exc:
                key = type(exc).__name__
                self.errors[key] = self.errors.get(key, 0) + 1
                self.stop_event.set()
                break
            if data:
                self.completed += 1
                self.completed_by_ep[endpoint] = (
                    self.completed_by_ep.get(endpoint, 0) + 1)
                self.queue.put((endpoint, bytes(data)))

    def drain_pending(self, max_items=None):
        count = 0
        while max_items is None or count < max_items:
            try:
                endpoint, data = self.queue.get_nowait()
            except queue.Empty:
                break
            update_prle_stream_stats(self.stats, endpoint, data)
            count += 1
        return count

    def pump_until(self, deadline, parse=True):
        while time.monotonic() < deadline and not self.stop_event.is_set():
            if parse:
                self.drain_pending()
            time.sleep(0.001)
        if parse:
            self.drain_pending()

    def close(self):
        self.stop_event.set()
        for thread in self.threads:
            thread.join(timeout=max(self.timeout_ms / 1000.0, 0.1) + 0.1)
        self.drain_pending()
        if self.handle is not None:
            try:
                self.handle.releaseInterface(INTERFACE_LA)
            except usb1.USBError:
                pass
            self.handle.close()
            self.handle = None
        self.context.close()
        self.stats["async_completed"] = self.completed
        self.stats["async_completed_by_ep"] = dict(self.completed_by_ep)
        self.stats["async_errors"] = dict(self.errors)
        self.stats["async_timeouts"] = self.timeouts
        self.stats["async_pending_high_watermark"] = 0
        self.stats["async_ordered_high_watermark"] = 1


def write_prle_raw_blocks(path, blocks_by_sequence):
    path = waveform_output_path(path)
    ensure_output_parent_dir(path)
    with open(path, "wb") as f:
        for sequence in sorted(blocks_by_sequence):
            f.write(blocks_by_sequence[sequence])
    return path


def decode_la_prle_block_header(raw):
    size = struct.calcsize(LA_PRLE_BLOCK_HEADER_FMT)
    if len(raw) < size:
        raise RuntimeError(f"short PRLE block header: {len(raw)} bytes")
    values = struct.unpack_from(LA_PRLE_BLOCK_HEADER_FMT, raw, 0)
    keys = (
        "magic", "version", "header_bytes", "flags", "mode", "sequence",
        "block_idx", "block_bytes", "payload_bytes", "frame_count",
        "sample_rate_hz", "channel_mask", "bytes_observed",
        "raw_bytes_encoded",
    )
    header = dict(zip(keys, values))
    if header["magic"] != LA_PRLE_BLOCK_HEADER_MAGIC:
        raise RuntimeError(
            f"bad PRLE block header magic: 0x{header['magic']:08x}")
    return header


def read_prle_psram_blocks(dev, status, timeout_ms=None):
    header_size = struct.calcsize(LA_PRLE_BLOCK_HEADER_FMT)
    block_bytes = int(status.get("psram_block_bytes") or LA_PRLE_DEFAULT_STREAM_CHUNK_SIZE)
    block_count = int(status.get("psram_block_count") or 0)
    finalized = int(status.get("psram_block_finalized_count") or 0)
    ready = int(status.get("psram_block_ready_count") or 0)
    target_blocks = min(max(finalized, ready), block_count) if block_count else max(finalized, ready)
    blocks_by_sequence = {}
    stats = {
        "requested_blocks": int(target_blocks),
        "read_blocks": 0,
        "bad_headers": 0,
        "invalid_lengths": 0,
        "short_blocks": 0,
        "duplicate_sequences": 0,
        "sequence_errors": 0,
        "missing_sequences": 0,
        "bytes": 0,
        "payload_bytes": 0,
        "first_sequence": None,
        "last_sequence": None,
    }
    if block_bytes <= 0 or target_blocks <= 0:
        return blocks_by_sequence, stats

    for physical_block in range(target_blocks):
        offset = physical_block * block_bytes
        header_raw = ctrl_la_prle_bench_read(dev, offset, header_size, timeout_ms)
        if len(header_raw) < header_size:
            stats["short_blocks"] += 1
            continue
        try:
            header = decode_la_prle_block_header(header_raw)
        except RuntimeError:
            stats["bad_headers"] += 1
            continue
        header_bytes = int(header["header_bytes"])
        payload_bytes = int(header["payload_bytes"])
        logical_len = header_bytes + payload_bytes
        if (header_bytes < header_size or
                int(header["block_bytes"]) < header_bytes or
                payload_bytes > int(header["block_bytes"]) - header_bytes or
                logical_len <= header_bytes):
            stats["invalid_lengths"] += 1
            continue
        block = ctrl_la_prle_bench_read(dev, offset, logical_len, timeout_ms)
        if len(block) < logical_len:
            stats["short_blocks"] += 1
            continue
        sequence = int(header["sequence"])
        if sequence in blocks_by_sequence:
            stats["duplicate_sequences"] += 1
        blocks_by_sequence[sequence] = bytes(block)
        stats["read_blocks"] += 1
        stats["bytes"] += len(block)
        stats["payload_bytes"] += payload_bytes

    sequences = sorted(blocks_by_sequence)
    if sequences:
        stats["first_sequence"] = int(sequences[0])
        stats["last_sequence"] = int(sequences[-1])
        expected = 0
        missing = 0
        sequence_errors = 0
        for sequence in sequences:
            if sequence != expected:
                sequence_errors += 1
                if sequence > expected:
                    missing += sequence - expected
                expected = sequence
            expected += 1
        stats["sequence_errors"] = int(sequence_errors)
        stats["missing_sequences"] = int(missing)
    return blocks_by_sequence, stats


def decode_varint_u32(data, offset, end):
    value = 0
    shift = 0
    for _ in range(5):
        if offset >= end:
            raise RuntimeError("short PRLE varint")
        byte = data[offset]
        offset += 1
        value |= (byte & 0x7F) << shift
        if (byte & 0x80) == 0:
            return value, offset
        shift += 7
    raise RuntimeError("oversized PRLE varint")


def parse_la_channel_header(data, offset, end):
    if offset + LA_CHANNEL_HEADER_SIZE > end:
        raise RuntimeError("short LA channel header")
    values = struct.unpack_from(LA_CHANNEL_HEADER_FMT, data, offset)
    keys = ("channel", "encoding", "initial_level", "aux",
            "encoded_len", "run_count")
    return dict(zip(keys, values))


def parse_la_prle_pair_frame_header(data, offset, end):
    if offset + LA_FRAME_HEADER_SIZE > end:
        raise RuntimeError("short PRLE pair frame header")
    values = struct.unpack_from(LA_FRAME_HEADER_FMT, data, offset)
    keys = (
        "magic", "version", "header_len", "sequence", "sample_rate_hz",
        "pair_mask", "sample_count", "payload_len", "flags",
        "raw_len", "raw_overflow", "raw_total",
    )
    header = dict(zip(keys, values))
    if header["magic"] != LA_PRLE_PAIR_FRAME_MAGIC:
        raise RuntimeError(
            f"bad PRLE pair frame magic: 0x{header['magic']:08x}")
    if header["header_len"] != LA_FRAME_HEADER_SIZE:
        raise RuntimeError(
            f"unsupported PRLE pair header length: {header['header_len']}")
    frame_end = offset + header["header_len"] + header["payload_len"]
    if frame_end > end:
        raise RuntimeError(
            f"short PRLE pair frame payload: need {frame_end - offset}, "
            f"have {end - offset}")
    return header, frame_end


def prle_logical_to_physical(channel_map, logical_ch):
    if channel_map and 0 <= logical_ch < len(channel_map.get("logical_to_physical", [])):
        physical = int(channel_map["logical_to_physical"][logical_ch])
        return physical if 0 <= physical < 16 else None
    return logical_ch if 0 <= logical_ch < 16 else None


def apply_prle_pair_byte(logic, sample_base, sample_count, pair, pair_byte,
                         channel_map=None):
    even_logical = pair * 2
    odd_logical = even_logical + 1
    even_ch = prle_logical_to_physical(channel_map, even_logical)
    odd_ch = prle_logical_to_physical(channel_map, odd_logical)
    even_byte = 0 if even_ch is not None and even_ch < 8 else 1
    odd_byte = 0 if odd_ch is not None and odd_ch < 8 else 1
    even_mask = 1 << (even_ch & 7) if even_ch is not None else 0
    odd_mask = 1 << (odd_ch & 7) if odd_ch is not None else 0
    for phase in range(4):
        sample = sample_base + phase
        if sample >= sample_count:
            return
        out = sample * 2
        if even_mask and (pair_byte & (1 << phase)):
            logic[out + even_byte] |= even_mask
        if odd_mask and (pair_byte & (1 << (4 + phase))):
            logic[out + odd_byte] |= odd_mask


def apply_prle_pair_word(logic, sample_base, sample_count, pair, value,
                         channel_map=None):
    for group in range(8):
        pair_byte = (value >> (group * 8)) & 0xFF
        apply_prle_pair_byte(logic, sample_base + group * 4,
                             sample_count, pair, pair_byte, channel_map)


def decode_prle_pair_channel_to_logic(logic, sample_count, pair, payload, header,
                                      channel_map=None):
    if header["encoding"] == LA_ENCODING_RAW:
        if header["aux"] != 0:
            raise RuntimeError(f"unsupported PRLE raw aux: {header['aux']}")
        expected_groups = (sample_count + 3) // 4
        if len(payload) != expected_groups:
            raise RuntimeError(
                f"PRLE raw pair {pair} length {len(payload)}, "
                f"expected {expected_groups}")
        for group, pair_byte in enumerate(payload):
            apply_prle_pair_byte(logic, group * 4, sample_count, pair,
                                 pair_byte, channel_map)
        return

    if header["encoding"] != LA_ENCODING_WORD_RLE:
        raise RuntimeError(
            f"unsupported PRLE channel encoding: {header['encoding']}")
    if header["aux"] != LA_WORD_RLE_UNIT_BYTES:
        raise RuntimeError(
            f"unsupported PRLE word unit: {header['aux']}")
    offset = 0
    end = len(payload)
    word_index = 0
    run_count = 0
    while offset < end:
        if offset + LA_WORD_RLE_UNIT_BYTES > end:
            raise RuntimeError("short PRLE u64 word")
        value = struct.unpack_from("<Q", payload, offset)[0]
        offset += LA_WORD_RLE_UNIT_BYTES
        run, offset = decode_varint_u32(payload, offset, end)
        run_count += 1
        for _ in range(run):
            apply_prle_pair_word(logic, word_index * 32, sample_count,
                                 pair, value, channel_map)
            word_index += 1
    expected_words = (sample_count + 31) // 32
    if word_index != expected_words:
        raise RuntimeError(
            f"PRLE pair {pair} decoded {word_index} words, "
            f"expected {expected_words}")
    if run_count != header["run_count"]:
        raise RuntimeError(
            f"PRLE pair {pair} decoded {run_count} runs, "
            f"header says {header['run_count']}")


def remap_prle_logical_word_to_physical(word, channel_map):
    if not channel_map:
        return word & 0xFFFF
    out = 0
    for logical_ch in range(16):
        if word & (1 << logical_ch):
            physical = prle_logical_to_physical(channel_map, logical_ch)
            if physical is not None:
                out |= 1 << physical
    return out & 0xFFFF


def decode_prle_pair_frame_to_sigrok_logic(frame, channel_map=None):
    header, frame_end = parse_la_prle_pair_frame_header(frame, 0, len(frame))
    if frame_end != len(frame):
        raise RuntimeError(
            f"PRLE frame length mismatch: header {frame_end}, "
            f"buffer {len(frame)}")
    sample_count = int(header["sample_count"])
    if int(header["flags"]) & LA_PRLE_PAIR_FRAME_FLAG_GROUP_RAW_16CH_4S:
        payload = frame[header["header_len"]:frame_end]
        if len(payload) != int(header["raw_len"]):
            raise RuntimeError(
                f"PRLE group raw length {len(payload)}, "
                f"expected raw_len {header['raw_len']}")
        samples = decode_la_reordered_block(payload)
        if len(samples) != sample_count:
            raise RuntimeError(
                f"PRLE group raw samples {len(samples)}, "
                f"expected {sample_count}")
        logic = bytearray(sample_count * 2)
        for index, word in enumerate(samples):
            word = remap_prle_logical_word_to_physical(word, channel_map)
            out = index * 2
            logic[out] = word & 0xFF
            logic[out + 1] = (word >> 8) & 0xFF
        return bytes(logic), header

    logic = bytearray(sample_count * 2)
    offset = header["header_len"]
    payload_end = frame_end
    seen_pairs = 0
    while offset < payload_end:
        ch_header = parse_la_channel_header(frame, offset, payload_end)
        offset += LA_CHANNEL_HEADER_SIZE
        encoded_len = int(ch_header["encoded_len"])
        if offset + encoded_len > payload_end:
            raise RuntimeError("PRLE channel payload exceeds frame")
        pair = int(ch_header["channel"])
        if pair >= 8:
            raise RuntimeError(f"invalid PRLE pair index: {pair}")
        decode_prle_pair_channel_to_logic(
            logic, sample_count, pair, frame[offset:offset + encoded_len],
            ch_header, channel_map)
        seen_pairs |= 1 << pair
        offset += encoded_len
    expected_pairs = int(header["pair_mask"]) & 0xFF
    if seen_pairs != expected_pairs:
        raise RuntimeError(
            f"PRLE pair mask mismatch: seen 0x{seen_pairs:02x}, "
            f"expected 0x{expected_pairs:02x}")
    return bytes(logic), header


def iter_prle_frames_from_block(block):
    block_header = decode_la_prle_block_header(
        block[:struct.calcsize(LA_PRLE_BLOCK_HEADER_FMT)])
    header_len = int(block_header["header_bytes"])
    payload_len = int(block_header["payload_bytes"])
    payload_start = header_len
    payload_end = payload_start + payload_len
    if header_len < struct.calcsize(LA_PRLE_BLOCK_HEADER_FMT):
        raise RuntimeError(f"invalid PRLE block header length: {header_len}")
    if payload_end > len(block):
        raise RuntimeError(
            f"short PRLE block payload: need {payload_end}, have {len(block)}")

    offset = payload_start
    frame_index = 0
    while offset < payload_end:
        frame_header, frame_end = parse_la_prle_pair_frame_header(
            block, offset, payload_end)
        yield block_header, frame_header, block[offset:frame_end]
        offset = frame_end
        frame_index += 1
    if frame_index != int(block_header["frame_count"]):
        raise RuntimeError(
            f"PRLE block sequence {block_header['sequence']} frame count "
            f"{frame_index}, header says {block_header['frame_count']}")


def decode_prle_blocks_to_sigrok_logic(blocks_by_sequence, strict=True,
                                       channel_map=None):
    frames = []
    sample_rate_hz = 0
    sample_count = 0
    for sequence in sorted(blocks_by_sequence):
        block = blocks_by_sequence[sequence]
        for block_header, frame_header, frame in iter_prle_frames_from_block(block):
            frame_logic, decoded_header = decode_prle_pair_frame_to_sigrok_logic(
                frame, channel_map=channel_map)
            if sample_rate_hz == 0:
                sample_rate_hz = int(decoded_header["sample_rate_hz"])
            elif sample_rate_hz != int(decoded_header["sample_rate_hz"]):
                raise RuntimeError("PRLE sample rate changed inside stream")
            frame_sequence = int(decoded_header["sequence"])
            frames.append((frame_sequence, block_header, decoded_header, frame_logic))
            sample_count += int(decoded_header["sample_count"])
    frames.sort(key=lambda item: item[0])
    logic = bytearray()
    frame_infos = []
    last_frame_sequence = None
    frame_sequence_errors = []
    for frame_sequence, block_header, decoded_header, frame_logic in frames:
        if (last_frame_sequence is not None and
                frame_sequence != last_frame_sequence + 1):
            error = {
                "previous": int(last_frame_sequence),
                "current": int(frame_sequence),
            }
            if strict:
                raise RuntimeError(
                    f"PRLE frame sequence jump: {last_frame_sequence} -> "
                    f"{frame_sequence}")
            frame_sequence_errors.append(error)
        last_frame_sequence = frame_sequence
        sample_base = len(logic) // 2
        samples = int(decoded_header["sample_count"])
        first_word = frame_logic[0] | (frame_logic[1] << 8) if len(frame_logic) >= 2 else None
        last_word = (frame_logic[-2] | (frame_logic[-1] << 8)
                     if len(frame_logic) >= 2 else None)
        frame_infos.append({
            "sample_base": sample_base,
            "sample_end": sample_base + samples,
            "sample_count": samples,
            "frame_sequence": int(decoded_header["sequence"]),
            "block_sequence": int(block_header["sequence"]),
            "block_idx": int(block_header["block_idx"]),
            "block_bytes": int(block_header["block_bytes"]),
            "block_payload_bytes": int(block_header["payload_bytes"]),
            "block_frame_count": int(block_header["frame_count"]),
            "bytes_observed": int(block_header["bytes_observed"]),
            "raw_bytes_encoded": int(block_header["raw_bytes_encoded"]),
            "frame_payload_len": int(decoded_header["payload_len"]),
            "frame_flags": int(decoded_header["flags"]),
            "frame_raw_len": int(decoded_header["raw_len"]),
            "first_word": first_word,
            "last_word": last_word,
        })
        logic += frame_logic
    return bytes(logic), {
        "blocks": len(blocks_by_sequence),
        "frames": len(frames),
        "samples": sample_count,
        "sample_rate_hz": sample_rate_hz,
        "frame_infos": frame_infos,
        "frame_sequence_errors": frame_sequence_errors,
    }


def ctrl_la_hw_pattern_config(dev, selector, value):
    if value < 0 or value > 0x0FFFFFFF:
        raise ValueError("LA hardware pattern config value out of range")
    w_value = ((selector & 0x0F) << 12) | ((int(value) >> 16) & 0x0FFF)
    w_index = int(value) & 0xFFFF
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_HW_PATTERN_CONFIG, w_value, w_index, None)


def ctrl_la_hw_pattern_start(dev, kind):
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_HW_PATTERN_START, int(kind) & 0xFFFF, 0, None)


def ctrl_la_hw_pattern_stop(dev):
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_HW_PATTERN_STOP, 0, 0, None)


def ctrl_la_hw_pattern_info(dev, timeout_ms=None):
    raw = bytes(dev.ctrl_transfer(CTRL_IN, REQ_LA_HW_PATTERN_INFO, 0, 0,
                                  struct.calcsize(LA_HW_PATTERN_FMT), timeout_ms))
    values = struct.unpack(LA_HW_PATTERN_FMT, raw)
    if values[0] != LA_HW_PATTERN_MAGIC:
        raise RuntimeError("bad LA hardware pattern magic")
    keys = (
        "magic", "version", "reserved", "enabled", "kind",
        "gpio0", "gpio1", "gpio2", "gpio3", "spi_clock_hz",
        "uart_baud", "tx_bytes", "error_count", "last_error",
        "task_running",
    )
    return dict(zip(keys, values))


def ctrl_la_debug_capture_start(dev, sample_rate_hz):
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_DEBUG_CAPTURE_START,
                      (sample_rate_hz >> 16) & 0xFFFF,
                      sample_rate_hz & 0xFFFF, None)


def ctrl_la_debug_capture_clear(dev):
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_DEBUG_CAPTURE_CLEAR, 0, 0, None)


def ctrl_la_debug_capture_info(dev):
    raw = bytes(dev.ctrl_transfer(CTRL_IN, REQ_LA_DEBUG_CAPTURE_INFO, 0, 0,
                                  struct.calcsize(LA_DEBUG_CAPTURE_INFO_FMT)))
    values = struct.unpack(LA_DEBUG_CAPTURE_INFO_FMT, raw)
    if values[0] != LA_DEBUG_CAPTURE_MAGIC:
        raise RuntimeError("bad LA debug capture magic")
    keys = (
        "magic", "version", "state", "sample_rate_hz", "requested_len",
        "captured_len", "captured", "overflow", "last_error",
    )
    return dict(zip(keys, values))


def ctrl_la_debug_capture_read(dev, offset, length):
    return bytes(dev.ctrl_transfer(CTRL_IN, REQ_LA_DEBUG_CAPTURE_READ,
                                   (offset >> 16) & 0xFFFF,
                                   offset & 0xFFFF, length))


def ctrl_la_loopback_set(dev, enabled, value_mask):
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_LOOPBACK_SET,
                      1 if enabled else 0, value_mask & 0x0F, None)


def ctrl_la_loopback_info(dev):
    raw = bytes(dev.ctrl_transfer(CTRL_IN, REQ_LA_LOOPBACK_INFO, 0, 0,
                                  struct.calcsize(LA_LOOPBACK_INFO_FMT)))
    values = struct.unpack(LA_LOOPBACK_INFO_FMT, raw)
    if values[0] != LA_LOOPBACK_MAGIC:
        raise RuntimeError("bad LA loopback magic")
    keys = (
        "magic", "version", "enabled", "value_mask",
        "gpio0", "gpio1", "gpio2", "gpio3",
    )
    return dict(zip(keys, values))


LA_PATTERN_MODES = {
    "alt-5a": 1,
    "counter": 2,
    "walking": 3,
}


def ctrl_la_pattern_start(dev, mode, frequency_hz):
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_PATTERN_START,
                      LA_PATTERN_MODES[mode], int(frequency_hz) & 0xFFFF, None)


def ctrl_la_pattern_stop(dev):
    dev.ctrl_transfer(CTRL_OUT, REQ_LA_PATTERN_STOP, 0, 0, None)


def ctrl_la_pattern_info(dev):
    raw = bytes(dev.ctrl_transfer(CTRL_IN, REQ_LA_PATTERN_INFO, 0, 0,
                                  struct.calcsize(LA_PATTERN_INFO_FMT)))
    values = struct.unpack(LA_PATTERN_INFO_FMT, raw)
    if values[0] != LA_PATTERN_MAGIC:
        raise RuntimeError("bad LA pattern magic")
    keys = (
        "magic", "version", "enabled", "mode", "frequency_hz",
        "value_mask", "step", "gpio0", "gpio1", "gpio2", "gpio3",
        "dedicated_enabled", "dedicated_out_mask", "dedicated_out_offset",
        "dedicated_init_err",
    )
    return dict(zip(keys, values))


def ctrl_gpio_pin_test(dev, gpio, mode):
    dev.ctrl_transfer(CTRL_OUT, REQ_GPIO_PIN_TEST, gpio & 0xFFFF, mode & 0xFFFF, None)


def ctrl_gpio_pin_read(dev, gpio):
    raw = bytes(dev.ctrl_transfer(CTRL_IN, REQ_GPIO_PIN_READ, gpio & 0xFFFF, 0,
                                  struct.calcsize(GPIO_PIN_READ_FMT)))
    values = struct.unpack(GPIO_PIN_READ_FMT, raw)
    if values[0] != GPIO_PIN_READ_MAGIC:
        raise RuntimeError("bad GPIO pin read magic")
    return {
        "magic": values[0],
        "gpio": values[1],
        "level": values[2],
    }


def ctrl_boot_rom_ep0(dev):
    dev.ctrl_transfer(CTRL_OUT, REQ_BOOT_ROM_EP0, 0, 0, None)


def gpio_pin_test(args):
    modes = {
        "input": 0,
        "low": 1,
        "high": 2,
    }
    dev = find_device(INTERFACE_LA, claim=bool(args.stream_usb), configure=False)
    ctrl_gpio_pin_test(dev, args.gpio, modes[args.gpio_mode])
    print(f"GPIO{args.gpio} set to {args.gpio_mode}")


def gpio_pin_read(args):
    dev = find_device(INTERFACE_LA, claim=False, configure=False)
    print(ctrl_gpio_pin_read(dev, args.gpio))


def gpio_loopback_read(args):
    dev = find_device(INTERFACE_LA, claim=False, configure=False)
    low = high = None
    try:
        ctrl_gpio_pin_test(dev, args.dst_gpio, 0)
        ctrl_gpio_pin_test(dev, args.src_gpio, 1)
        time.sleep(args.settle_seconds)
        low = ctrl_gpio_pin_read(dev, args.dst_gpio)
        ctrl_gpio_pin_test(dev, args.src_gpio, 2)
        time.sleep(args.settle_seconds)
        high = ctrl_gpio_pin_read(dev, args.dst_gpio)
        print(f"GPIO{args.src_gpio}->GPIO{args.dst_gpio} low_read={low['level']} high_read={high['level']}")
        print({"low": low, "high": high})
        if low["level"] != 0 or high["level"] != 1:
            raise RuntimeError(
                f"GPIO loopback read failed: expected low/high 0/1, got {low['level']}/{high['level']}"
            )
    finally:
        ctrl_gpio_pin_test(dev, args.src_gpio, 0)
        ctrl_gpio_pin_test(dev, args.dst_gpio, 0)
        print(f"GPIO{args.src_gpio} and GPIO{args.dst_gpio} restored to input")


def gpio_square_wave(args):
    if args.frequency_hz <= 0:
        raise RuntimeError("--frequency-hz must be positive")
    if args.seconds <= 0:
        raise RuntimeError("--seconds must be positive")

    dev = find_device(INTERFACE_LA, claim=False, configure=False)
    half_period = 0.5 / args.frequency_hz
    cycles = max(1, int(args.seconds * args.frequency_hz))
    print(f"GPIO{args.gpio} square wave: {args.frequency_hz:g} Hz, {cycles} cycles")
    try:
        for _ in range(cycles):
            ctrl_gpio_pin_test(dev, args.gpio, 2)
            time.sleep(half_period)
            ctrl_gpio_pin_test(dev, args.gpio, 1)
            time.sleep(half_period)
    finally:
        ctrl_gpio_pin_test(dev, args.gpio, 0)
        print(f"GPIO{args.gpio} restored to input")


def read_la_debug_capture(dev, captured_len, chunk_size):
    out = bytearray()
    offset = 0
    while offset < captured_len:
        length = min(chunk_size, captured_len - offset, 4096)
        chunk = ctrl_la_debug_capture_read(dev, offset, length)
        if not chunk:
            break
        out += chunk
        offset += len(chunk)
    if len(out) != captured_len:
        raise RuntimeError(f"short LA debug read: expected {captured_len}, got {len(out)}")
    return bytes(out)


def decode_la_reordered_block(raw):
    if len(raw) % 8:
        raise RuntimeError(f"reordered raw length must be 8-byte aligned, got {len(raw)}")
    samples = []
    for group in range(len(raw) // 8):
        group_bytes = raw[group * 8:(group + 1) * 8]
        for sample_phase in range(4):
            word = 0
            for channel in range(16):
                pair = channel >> 1
                shift = ((channel & 1) << 2) + sample_phase
                if (group_bytes[pair] >> shift) & 1:
                    word |= 1 << channel
            samples.append(word)
    return samples


def expected_sample(pattern, index):
    if pattern == "static-low":
        return 0x0000
    if pattern == "static-high":
        return 0xFFFF
    if pattern == "counter16":
        return index & 0xFFFF
    if pattern == "alternating-aaaa-5555":
        return 0xAAAA if (index & 1) == 0 else 0x5555
    if pattern == "walking-channel":
        return 1 << (index & 15)
    raise ValueError(f"unsupported expected pattern: {pattern}")


def compare_la_samples(samples, pattern):
    for index, actual in enumerate(samples):
        expected = expected_sample(pattern, index)
        if actual != expected:
            return {
                "ok": False,
                "index": index,
                "group": index // 4,
                "sample_phase": index & 3,
                "expected": expected,
                "actual": actual,
                "xor": expected ^ actual,
            }
    return {"ok": True, "count": len(samples)}


def compare_la_static_mask(samples, expected_mask, compare_mask):
    for index, actual in enumerate(samples):
        diff = (actual ^ expected_mask) & compare_mask
        if diff:
            return {
                "ok": False,
                "index": index,
                "group": index // 4,
                "sample_phase": index & 3,
                "expected": expected_mask,
                "actual": actual,
                "compare_mask": compare_mask,
                "diff": diff,
            }
    return {"ok": True, "count": len(samples)}


def allowed_pattern_values(mode):
    if mode == "alt-5a":
        return {0x5, 0xA}
    if mode == "counter":
        return set(range(16))
    if mode == "walking":
        return {0x1, 0x2, 0x4, 0x8}
    raise ValueError(f"unsupported LA pattern mode: {mode}")


def compare_la_dynamic_pattern(samples, mode, compare_mask, shift):
    allowed = allowed_pattern_values(mode)
    seen = set()
    for index, actual in enumerate(samples):
        value = (actual & compare_mask) >> shift
        if value not in allowed:
            return {
                "ok": False,
                "index": index,
                "group": index // 4,
                "sample_phase": index & 3,
                "actual": actual,
                "value": value,
                "allowed": sorted(allowed),
            }
        seen.add(value)
    if len(seen) < 2:
        return {
            "ok": False,
            "index": 0,
            "group": 0,
            "sample_phase": 0,
            "actual": samples[0] if samples else 0,
            "value": next(iter(seen)) if seen else None,
            "allowed": sorted(allowed),
            "too_few_states": True,
        }
    return {"ok": True, "count": len(samples), "seen": sorted(seen)}


def write_decoded_samples(samples, output_path):
    lines = ["index,sample_hex"]
    for index, sample in enumerate(samples):
        lines.append(f"{index},0x{sample:04x}")
    text = "\n".join(lines) + "\n"
    if output_path == "-":
        print(text, end="")
    else:
        with open(output_path, "w", encoding="utf-8") as f:
            f.write(text)


def decode_la_reordered_block_with_offset(raw, offset):
    offset = int(offset)
    if offset < 0 or offset >= 8:
        raise ValueError("--raw-byte-offset must be 0..7")
    view = raw[offset:]
    view = view[:len(view) & ~7]
    return decode_la_reordered_block(view)


def best_static_debug_byte_offset(raw, expected, compare_mask):
    best = None
    for offset in range(8):
        samples = decode_la_reordered_block_with_offset(raw, offset)
        result = compare_la_static_mask(samples, expected, compare_mask)
        bad = 0
        if not result["ok"]:
            bad = sum(1 for sample in samples
                      if (sample & compare_mask) != (expected & compare_mask))
        candidate = (bad, offset, len(samples))
        if best is None or candidate < best:
            best = candidate
    return best[1]


def la_debug_reorder_capture(args):
    dev = find_device(INTERFACE_LA, claim=False, configure=False)
    try:
        ctrl_la_debug_capture_clear(dev)
        ctrl_la_raw_mem_set_clock(dev, args.rx_clock, args.rx_clk_gpio,
                                  args.rx_sample_edge)
        ctrl_la_debug_capture_start(dev, args.sample_rate_hz)
        deadline = time.perf_counter() + args.timeout_ms / 1000.0
        info = ctrl_la_debug_capture_info(dev)
        while not info["captured"] and time.perf_counter() < deadline:
            time.sleep(0.01)
            info = ctrl_la_debug_capture_info(dev)
        if not info["captured"]:
            raise RuntimeError(f"LA debug capture timed out: {info}")

        raw = read_la_debug_capture(dev, info["captured_len"], args.control_chunk_size)
        byte_offset = int(args.raw_byte_offset)
        if args.auto_byte_offset:
            if args.expected_static_mask is None:
                raise RuntimeError("--auto-byte-offset requires --expected-static-mask")
            byte_offset = best_static_debug_byte_offset(
                raw, args.expected_static_mask, args.compare_mask)
        samples = decode_la_reordered_block_with_offset(raw, byte_offset)

        if args.raw_output:
            with open(args.raw_output, "wb") as f:
                f.write(raw)
        if args.decoded_output:
            write_decoded_samples(samples, args.decoded_output)

        print(f"capture info: {info}")
        print(f"raw byte offset: {byte_offset}")
        print(f"decoded samples: {len(samples)}")
        preview = samples[:args.preview_samples]
        if preview:
            print("preview:", " ".join(f"0x{sample:04x}" for sample in preview))

        if args.expected_pattern != "none":
            result = compare_la_samples(samples, args.expected_pattern)
            if not result["ok"]:
                raise RuntimeError(
                    "LA reorder mismatch: "
                    f"sample={result['index']} group={result['group']} "
                    f"phase={result['sample_phase']} "
                    f"expected=0x{result['expected']:04x} "
                    f"actual=0x{result['actual']:04x} xor=0x{result['xor']:04x}"
                )
            print(f"expected pattern {args.expected_pattern}: OK over {result['count']} samples")

        if args.expected_static_mask is not None:
            result = compare_la_static_mask(samples, args.expected_static_mask, args.compare_mask)
            if not result["ok"]:
                raise RuntimeError(
                    "LA static mask mismatch: "
                    f"sample={result['index']} group={result['group']} "
                    f"phase={result['sample_phase']} "
                    f"expected=0x{result['expected']:04x} "
                    f"actual=0x{result['actual']:04x} "
                    f"compare_mask=0x{result['compare_mask']:04x} "
                    f"diff=0x{result['diff']:04x}"
                )
            print(
                f"expected static mask 0x{args.expected_static_mask:04x} "
                f"under compare mask 0x{args.compare_mask:04x}: OK over {result['count']} samples"
            )

        if args.expected_dynamic_pattern != "none":
            result = compare_la_dynamic_pattern(
                samples, args.expected_dynamic_pattern, args.compare_mask, args.pattern_shift
            )
            if not result["ok"]:
                extra = " too_few_states" if result.get("too_few_states") else ""
                raise RuntimeError(
                    "LA dynamic pattern mismatch: "
                    f"sample={result['index']} group={result['group']} "
                    f"phase={result['sample_phase']} "
                    f"actual=0x{result['actual']:04x} value={result['value']} "
                    f"allowed={result['allowed']}{extra}"
                )
            print(
                f"expected dynamic pattern {args.expected_dynamic_pattern}: "
                f"OK over {result['count']} samples, seen={result['seen']}"
            )
    finally:
        ctrl_la_debug_capture_clear(dev)


def la_debug_pattern_capture(args):
    dev = find_device(INTERFACE_LA, claim=False, configure=False)
    try:
        ctrl_la_pattern_start(dev, args.pattern_mode, args.pattern_frequency_hz)
        print("pattern-start:", ctrl_la_pattern_info(dev))
        time.sleep(args.pattern_settle_seconds)
        args.expected_dynamic_pattern = args.pattern_mode
        la_debug_reorder_capture(args)
    finally:
        dev = find_device(INTERFACE_LA, claim=False, configure=False)
        ctrl_la_pattern_stop(dev)
        print("pattern-stop:", ctrl_la_pattern_info(dev))


def parse_la_frame(data):
    if len(data) < LA_FRAME_HEADER_SIZE:
        raise RuntimeError(f"short LA frame: {len(data)} bytes")
    values = struct.unpack_from(LA_FRAME_HEADER_FMT, data, 0)
    if values[0] != LA_FRAME_MAGIC:
        raise RuntimeError(f"bad LA frame magic: 0x{values[0]:08x}")
    keys = (
        "magic", "version", "header_len", "sequence", "sample_rate_hz",
        "channel_mask", "sample_count", "payload_len", "flags",
        "raw_len", "rx_overflow", "raw_total",
    )
    return dict(zip(keys, values))


class LaFrameReader:
    def __init__(self, dev, chunk_size, timeout_ms):
        self.dev = dev
        self.chunk_size = chunk_size
        self.timeout_ms = timeout_ms
        self.buffer = bytearray()
        self.bulk_reads = 0
        self.bulk_bytes = 0

    def read_bulk(self):
        data = usb_bulk_read_direct(self.dev, EP_LA_IN0, INTERFACE_LA,
                                    self.chunk_size, self.timeout_ms)
        self.bulk_reads += 1
        self.bulk_bytes += len(data)
        return data

    def read_frame(self):
        while len(self.buffer) < LA_FRAME_HEADER_SIZE:
            self.buffer.extend(self.read_bulk())

        header = parse_la_frame(self.buffer)
        expected_len = header["header_len"] + header["payload_len"]
        if expected_len < LA_FRAME_HEADER_SIZE:
            raise RuntimeError(f"invalid LA frame length: {expected_len}")

        while len(self.buffer) < expected_len:
            self.buffer.extend(self.read_bulk())

        data = bytes(self.buffer[:expected_len])
        del self.buffer[:expected_len]
        return data, header


def usb_bulk_read_direct(dev, ep, interface, length, timeout_ms):
    """Bypass PyUSB endpoint lookup, which fails on macOS when SET_CONFIGURATION stalls."""
    buff = array.array("B", [0]) * length
    handle = dev._ctx.managed_open()
    transferred = dev._ctx.backend.bulk_read(handle, ep, interface, buff, timeout_ms)
    return buff[:transferred].tobytes()


def drain_la_in(dev, chunk_size, max_reads=16, timeout_ms=50):
    drained = 0
    reads = 0
    for _ in range(max_reads):
        try:
            data = usb_bulk_read_direct(dev, EP_LA_IN0, INTERFACE_LA, chunk_size, timeout_ms)
        except usb.core.USBError:
            break
        if not data:
            break
        drained += len(data)
        reads += 1
    return reads, drained


def la_frame_timeout_ms(args):
    if args.sample_rate_hz <= 0:
        return args.timeout_ms
    frame_interval_ms = (1024 * 1000.0) / args.sample_rate_hz
    adaptive_ms = int(max(500.0, frame_interval_ms * 4.0 + 100.0))
    return min(args.timeout_ms, adaptive_ms)


def la_estimated_raw_bytes_per_sec(sample_rate_hz):
    return int(sample_rate_hz) * 2


def la_raw_buffer_example(sample_rate_hz):
    return (
        "code/hbprobe/tools/hbprobe_bulk.py la-capture-raw-buffer "
        f"--sample-rate {sample_rate_hz} "
        "--payload-bytes 8388608 --target-bytes 8323072 "
        "--rx-bytes 32768 --quiet"
    )


def la_streaming_guard(args):
    estimated = la_estimated_raw_bytes_per_sec(args.sample_rate_hz)
    if args.force_streaming or estimated <= LA_STREAM_SAFE_BYTES_PER_SEC:
        return
    print(
        "Legacy normal LA streaming is not enabled for this configuration: "
        f"estimated raw payload is {rate3(estimated)}, above the current "
        f"streaming guard {rate3(LA_STREAM_SAFE_BYTES_PER_SEC)}. "
        "The streaming encode/queue path cannot sustain 40MHz x 16ch today. "
        "Remove --legacy-streaming to use the product LA capture governor, "
        "or use direct raw-buffer mode explicitly for bounded high-rate capture:\n"
        f"  {la_raw_buffer_example(args.sample_rate_hz)}\n"
        "Pass --force-streaming only for diagnostics.",
        file=sys.stderr,
    )
    raise SystemExit(2)


def la_streaming_failure_message(status, reason, sample_rate_hz):
    rx_overflow = int(status.get("rx_overflow") or 0)
    comp_overflow = int(status.get("comp_overflow") or 0)
    usb_overflow = int(status.get("usb_overflow") or 0)
    if (rx_overflow or comp_overflow) and usb_overflow == 0:
        headline = (
            "Streaming encode/queue path did not keep up. "
            "Front-end may still be OK. Use direct raw-buffer mode for bounded high-rate capture."
        )
    else:
        headline = "LA streaming capture did not keep up with the requested sample rate."
    return (
        f"{headline} reason={reason} "
        f"rx_overflow={rx_overflow} "
        f"comp_overflow={comp_overflow} "
        f"usb_overflow={usb_overflow} "
        f"start_stage={status.get('la_start_stage')} "
        f"start_error=0x{int(status.get('la_start_error') or 0):08x}@"
        f"{status.get('la_start_error_line')} "
        f"raw_ring_high_watermark={status.get('raw_ring_high_watermark')} "
        f"comp_ring_high_watermark={status.get('comp_ring_high_watermark')} "
        f"partial_bytes_per_sec={status.get('partial_bytes_per_sec')} "
        f"raw_direct_pack_avg/max={status.get('raw_direct_pack_avg_us')}/"
        f"{status.get('raw_direct_pack_max_us')}us "
        f"recommended='{la_raw_buffer_example(sample_rate_hz)}'"
    )


def la_streaming_result_class(status, capture_error=None):
    overflow = any(int(status.get(name) or 0) for name in
                   ("rx_overflow", "comp_overflow", "usb_overflow"))
    if capture_error or overflow:
        return LA_RESULT_CAPTURE_OVERFLOW
    return LA_RESULT_STREAMING_LIVE


def la_raw_buffer_result_class(status, readback_safe, physical_overwritten,
                               no_data, requested_target_bytes,
                               target_bytes, forced_full=False):
    overflow = (
        int(status.get("rx_overflow") or 0) != 0 or
        int(status.get("raw_mem_edata_out_of_range_count") or 0) != 0 or
        int(status.get("raw_mem_buffer_overflow") or 0) != 0 or
        physical_overwritten or no_data or
        not bool(readback_safe) or
        int(status.get("raw_mem_capture_done") or 0) == 0
    )
    if overflow:
        return LA_RESULT_CAPTURE_OVERFLOW
    if forced_full or int(status.get("raw_mem_auto_stop_reason") or 0) == 2:
        return LA_RESULT_BOUNDED_FULL
    if requested_target_bytes > 0 and target_bytes > 0 and requested_target_bytes > target_bytes:
        return LA_RESULT_BOUNDED_FULL
    return LA_RESULT_BOUNDED_COMPLETE


def la_prle_stream_result_class(status):
    internal_error = any(int(status.get(name) or 0) for name in
                         ("psram_block_header_error_count",
                          "usb_stream_xfer_fail_count"))
    if internal_error or not int(status.get("done") or 0):
        return LA_RESULT_CAPTURE_OVERFLOW
    if int(status.get("psram_full_stop_requested") or 0):
        return LA_RESULT_BOUNDED_FULL
    realtime_overflow = any(int(status.get(name) or 0) for name in
                            ("raw_overflow", "encode_overflow",
                             "direct_overwrite_risk_count"))
    if realtime_overflow:
        return LA_RESULT_CAPTURE_OVERFLOW
    if int(status.get("psram_overflow") or 0) or int(status.get("psram_block_overflow_count") or 0):
        return LA_RESULT_BOUNDED_FULL
    return LA_RESULT_STREAMING_LIVE


def la_existing_dsl_path(sr_output):
    if not sr_output:
        return ""
    path = os.path.splitext(sr_output)[0] + ".dsl"
    return path if os.path.exists(path) else ""


def la_overflow_class(selected_mode, result_class, status):
    if result_class != LA_RESULT_CAPTURE_OVERFLOW:
        return "none"
    if selected_mode == "direct-psram-raw-buffer":
        if int(status.get("rx_overflow") or 0):
            return "front_end_overflow"
        if int(status.get("raw_mem_edata_out_of_range_count") or 0):
            return "internal_device_error"
        if int(status.get("raw_mem_buffer_overflow") or 0):
            return "capture_storage_overflow"
        if not int(status.get("raw_mem_capture_done") or 0):
            return "capture_incomplete"
        return "raw_buffer_invalid"
    if selected_mode == "block-worker-prle-usb-stream":
        if int(status.get("raw_overflow") or 0):
            return "front_end_or_queue_overflow"
        if int(status.get("encode_overflow") or 0):
            return "encoder_overflow"
        if int(status.get("direct_overwrite_risk_count") or 0):
            return "internal_buffer_overwrite_risk"
        if int(status.get("psram_overflow") or 0) or int(status.get("psram_block_overflow_count") or 0):
            return "capture_storage_overflow"
        if int(status.get("usb_stream_xfer_fail_count") or 0):
            return "usb_transfer_error"
        if not int(status.get("done") or 0):
            return "capture_incomplete"
        return "prle_capture_overflow"
    return "capture_overflow"


def la_prle_full_stop_reason(status):
    if not status or not int(status.get("psram_full_stop_requested") or 0):
        return 0
    return int(status.get("psram_full_stop_reason") or 0)


def la_recommended_action(selected_mode, result_class, overflow_class, status=None):
    if result_class in (LA_RESULT_STREAMING_LIVE, LA_RESULT_BOUNDED_COMPLETE):
        return "capture_complete"
    if result_class == LA_RESULT_BOUNDED_FULL:
        reason = la_prle_full_stop_reason(status)
        if selected_mode == "block-worker-prle-usb-stream":
            if reason == 2:
                return "raw_ring_pressure_stop_upload_saved_data"
            if reason in (1, 3):
                return "capture_depth_exceeded_upload_saved_data"
        return "capture_depth_exceeded_upload_saved_data"
    if selected_mode == "direct-psram-raw-buffer":
        if overflow_class == "capture_storage_overflow":
            return "increase_payload_or_reduce_capture_duration"
        if overflow_class == "front_end_overflow":
            return "lower_sample_rate_or_check_input_clock"
        return "retry_and_report_device_error_if_reproducible"
    if selected_mode == "block-worker-prle-usb-stream":
        if overflow_class in ("encoder_overflow", "front_end_or_queue_overflow"):
            return "lower_sample_rate_reduce_channels_or_force_more_pairs_raw"
        if overflow_class == "capture_storage_overflow":
            return "upload_saved_data_then_increase_psram_ring_or_reduce_duration"
        if overflow_class == "usb_transfer_error":
            return "retry_usb_or_use_bounded_capture"
    return "investigate_capture_overflow"


def la_user_message(selected_mode, result_class, overflow_class, status=None):
    if result_class in (LA_RESULT_STREAMING_LIVE, LA_RESULT_BOUNDED_COMPLETE):
        return "Capture completed. Saved artifacts are ready for PC/HBView."
    if result_class == LA_RESULT_BOUNDED_FULL:
        reason = la_prle_full_stop_reason(status)
        if selected_mode == "block-worker-prle-usb-stream" and reason == 2:
            return (
                "PRLE raw ring reached its protective pressure threshold and "
                "stopped cleanly before overwrite. Saved data is valid; "
                "upload/readout can continue. For a longer window, lower "
                "sample rate, reduce active channels, or force high-activity "
                "pairs to RAW."
            )
        if selected_mode == "block-worker-prle-usb-stream" and reason in (1, 3):
            return (
                "PRLE PSRAM storage reached its bounded stop threshold and "
                "stopped cleanly. Saved data is valid; upload/readout can "
                "continue. For a longer window, lower sample rate, reduce "
                "active channels, improve compression, or increase capture "
                "storage."
            )
        return (
            "Capture storage reached its configured depth and stopped cleanly. "
            "Saved data is valid; upload/readout can continue. For a longer "
            "window, lower sample rate, reduce active channels, improve "
            "compression, or increase capture storage."
        )
    if selected_mode == "block-worker-prle-usb-stream":
        if overflow_class in ("encoder_overflow", "front_end_or_queue_overflow"):
            return (
                "PRLE realtime path did not keep up. Lower sample rate, reduce "
                "active channel pairs, or force high-activity pairs to RAW. For "
                "high-entropy signals, use direct raw-buffer bounded capture."
            )
        if overflow_class == "capture_storage_overflow":
            return (
                "PRLE storage filled before a clean bounded stop. Treat the "
                "capture as incomplete; lower sample rate, reduce duration, or "
                "increase PSRAM ring size."
            )
        if overflow_class == "usb_transfer_error":
            return (
                "USB readout failed. Saved data may still exist on device if "
                "capture stopped cleanly; retry readout or rerun with shorter "
                "capture."
            )
    if selected_mode == "direct-psram-raw-buffer":
        if overflow_class == "front_end_overflow":
            return (
                "Raw front-end capture did not keep up. Lower sample rate or "
                "check external clock/input signal integrity."
            )
        if overflow_class == "capture_storage_overflow":
            return (
                "Raw capture buffer filled before the requested target. Use a "
                "larger payload, shorter duration, fewer channels, or lower "
                "sample rate."
            )
        if overflow_class == "internal_device_error":
            return (
                "Device reported an internal DMA/PARLIO address error. Retry "
                "after LA reset and report firmware logs if reproducible."
            )
    return (
        "Capture failed with an internal or unclassified error. Save the summary "
        "JSON and retry after LA reset; if reproducible, report the error fields."
    )


def la_product_summary(command, selected_mode, result_class, status,
                       requested_target_bytes=0, target_bytes=0,
                       payload_bytes=0, psram_bytes=0,
                       raw_output="", sr_output="", prle_output="",
                       trigger_info=None, decision_reason="",
                       high_entropy=None, readback_safe=None,
                       validity="", capture_config=None, extra=None):
    status = status or {}
    overflow_class = la_overflow_class(selected_mode, result_class, status)
    sample_rate_hz = int(status.get("sample_rate_hz") or 0)
    active_channels = int(status.get("active_channels") or 16)
    if selected_mode == "direct-psram-raw-buffer":
        captured_bytes = int(status.get("raw_mem_bytes_observed") or 0)
        readout_bytes = int(status.get("raw_mem_bytes_captured") or captured_bytes)
        raw_input_bps = int(status.get("raw_mem_theoretical_bytes_per_sec") or sample_rate_hz * 2)
        observed_bps = int(status.get("raw_mem_callback_window_bytes_per_sec") or 0)
        storage_bytes = int(status.get("raw_mem_payload_size") or payload_bytes)
    elif selected_mode == "block-worker-prle-usb-stream":
        captured_bytes = int(status.get("raw_bytes_encoded") or status.get("bytes_observed") or 0)
        readout_bytes = int(status.get("usb_stream_bytes_completed") or status.get("bytes_written") or 0)
        raw_input_bps = int(status.get("sample_rate_hz") or 0) * 2
        observed_bps = int(status.get("observed_bytes_per_sec") or 0)
        storage_bytes = int(status.get("psram_buffer_bytes") or psram_bytes)
    else:
        captured_bytes = int(status.get("raw_bytes") or 0)
        readout_bytes = int(status.get("usb_bytes") or 0)
        raw_input_bps = sample_rate_hz * 2
        observed_bps = int(status.get("partial_bytes_per_sec") or 0)
        storage_bytes = 0
    artifacts = {
        "raw_output": raw_output or "",
        "sr_output": sr_output or "",
        "dsl_output": la_existing_dsl_path(sr_output),
        "prle_output": prle_output or "",
        "trigger_raw_output": "",
        "trigger_sr_output": "",
        "trigger_dsl_output": "",
        "trigger_json_output": "",
    }
    if trigger_info:
        artifacts.update({
            "trigger_raw_output": trigger_info.get("raw_output") or "",
            "trigger_sr_output": trigger_info.get("sr_output") or "",
            "trigger_dsl_output": trigger_info.get("dsl_output") or "",
            "trigger_json_output": (
                os.path.splitext(trigger_info.get("raw_output") or "")[0] + ".json"
                if trigger_info.get("raw_output") else ""
            ),
        })
    config_pair_policy = (capture_config or {}).get("pair_policy") or {}
    pair_raw_mask = int(status.get("pair_policy_raw_mask") or
                        config_pair_policy.get("raw_mask") or 0)
    pair_mix_mask = int(status.get("pair_policy_mix_mask") or
                        config_pair_policy.get("mix_mask") or 0)
    raw_channel_mask = int(config_pair_policy.get("raw_channel_mask") or 0)
    pair_policy_text = config_pair_policy.get("text") or ""
    if selected_mode == "block-worker-prle-usb-stream" and not pair_policy_text:
        pair_policy_text = prle_pair_policy_text(pair_raw_mask, active_channels)
    pair_tier_40m = config_pair_policy.get("tier_40m")
    if selected_mode == "block-worker-prle-usb-stream" and pair_tier_40m is None:
        pair_tier_40m = prle_pair_policy_40m_tier(
            sample_rate_hz,
            pair_raw_mask,
            active_channels,
        )
    full_stop_reason = int(status.get("psram_full_stop_reason") or 0)
    full_stop_count = int(status.get("psram_full_stop_free_count") or 0)
    if full_stop_reason == 2:
        full_stop_metric_name = "raw_pending_blocks"
    elif full_stop_reason in (1, 3):
        full_stop_metric_name = "psram_free_blocks"
    else:
        full_stop_metric_name = "none"
    summary = {
        "schema": "hb_la_product_summary",
        "schema_version": LA_PRODUCT_SUMMARY_SCHEMA_VERSION,
        "command": command,
        "selected_mode": selected_mode,
        "result_class": result_class,
        "overflow_class": overflow_class,
        "recommended_action": la_recommended_action(
            selected_mode, result_class, overflow_class, status),
        "user_message": la_user_message(
            selected_mode, result_class, overflow_class, status),
        "decision_reason": decision_reason,
        "high_entropy": high_entropy,
        "sample_rate_hz": sample_rate_hz,
        "active_channels": active_channels,
        "channel_mask": int(status.get("channel_mask") or 0),
        "requested_target_bytes": int(requested_target_bytes or 0),
        "target_bytes": int(target_bytes or status.get("target_bytes") or 0),
        "payload_bytes": int(payload_bytes or 0),
        "storage_bytes": storage_bytes,
        "captured_bytes": captured_bytes,
        "readout_bytes": readout_bytes,
        "readback_safe": readback_safe,
        "validity": validity,
        "capture_config": capture_config or {},
        "pair_policy": {
            "active_pairs": prle_active_pair_count(active_channels),
            "raw_mask": pair_raw_mask,
            "mix_mask": pair_mix_mask,
            "raw_channel_mask": raw_channel_mask,
            "text": pair_policy_text,
            "tier_40m": pair_tier_40m,
        },
        "rates": {
            "raw_input_bytes_per_sec": raw_input_bps,
            "observed_bytes_per_sec": observed_bps,
            "usb_bytes_per_sec": int(status.get("usb_stream_bytes_per_sec") or 0),
        },
        "overflows": {
            "rx_overflow": int(status.get("rx_overflow") or 0),
            "raw_overflow": int(status.get("raw_overflow") or 0),
            "encode_overflow": int(status.get("encode_overflow") or 0),
            "psram_overflow": int(status.get("psram_overflow") or 0),
            "usb_overflow": int(status.get("usb_overflow") or 0),
            "edata_out_of_range": int(
                status.get("raw_mem_edata_out_of_range_count") or
                status.get("direct_edata_out_of_range_count") or 0),
            "overwrite_risk": int(status.get("direct_overwrite_risk_count") or 0),
        },
        "full_stop": {
            "requested": bool(int(status.get("psram_full_stop_requested") or 0)),
            "reason": full_stop_reason,
            "reason_text": LA_PRLE_FULL_STOP_REASONS.get(
                full_stop_reason, "unknown"),
            "threshold_blocks": int(status.get("psram_full_stop_threshold_blocks") or 0),
            "free_count": full_stop_count,
            "metric_name": full_stop_metric_name,
            "metric_count": full_stop_count,
            "raw_pending_blocks": full_stop_count if full_stop_reason == 2 else 0,
            "psram_free_blocks": full_stop_count if full_stop_reason in (1, 3) else 0,
            "ready_count": int(status.get("psram_full_stop_ready_count") or 0),
            "inflight_count": int(status.get("psram_full_stop_inflight_count") or 0),
            "sequence_low": int(status.get("psram_full_stop_sequence_low") or 0),
            "block_index": int(status.get("psram_full_stop_block_index") or 0),
        },
        "trigger": {
            "mode": (trigger_info or {}).get("trigger_mode") or "none",
            "ok": bool((trigger_info or {}).get("ok")),
            "channel": (trigger_info or {}).get("trigger_channel"),
            "edge": (trigger_info or {}).get("edge"),
            "sample_index": (trigger_info or {}).get("trigger_sample_index"),
            "window_start_sample": (trigger_info or {}).get("window_start_sample"),
            "window_end_sample": (trigger_info or {}).get("window_end_sample"),
            "sample_in_window": (trigger_info or {}).get("trigger_sample_in_window"),
        },
        "artifacts": artifacts,
    }
    if extra:
        summary.update(extra)
    return summary


def print_la_product_guidance(product_summary):
    if not product_summary:
        return
    print(
        "capture-guidance:",
        f"class={product_summary.get('result_class')}",
        f"overflow={product_summary.get('overflow_class')}",
        f"action={product_summary.get('recommended_action')}",
        f"message='{product_summary.get('user_message')}'",
    )


def la_capture_legacy_streaming(args):
    la_streaming_guard(args)
    dev = find_device(INTERFACE_LA, claim=True, configure=False)
    ctrl_la_reset(dev)
    ctrl_la_comp_policy(dev, LA_COMP_POLICIES[args.comp_policy])
    try:
        ctrl_la_start(dev, args.sample_rate_hz)
    except usb.core.USBError as exc:
        status = ctrl_la_status(dev)
        print("la-start-error:", exc, status)
        usb.util.release_interface(dev, INTERFACE_LA)
        raise SystemExit(2)
    print("la-start:", ctrl_la_status(dev))
    deadline = time.perf_counter() + args.seconds
    frames = 0
    total_raw = 0
    total_wire = 0
    read_timeout_ms = la_frame_timeout_ms(args)
    reader = LaFrameReader(dev, args.chunk_size, read_timeout_ms)
    capture_error = None
    stop_status = {}
    try:
        while time.perf_counter() < deadline:
            try:
                data, frame = reader.read_frame()
            except usb.core.USBTimeoutError:
                capture_error = f"LA IN timed out after {read_timeout_ms} ms"
                break
            frames += 1
            total_raw += frame["raw_len"]
            total_wire += len(data)
            if not args.quiet:
                ratio = frame["raw_len"] / len(data) if data else 0.0
                print(
                    f"frame={frame['sequence']} samples={frame['sample_count']} "
                    f"raw={frame['raw_len']} wire={len(data)} ratio={ratio:.2f} "
                    f"flags=0x{frame['flags']:08x} rx_overflow={frame['rx_overflow']}"
                )
    finally:
        ctrl_la_stop(dev)
        drain_reads, drain_bytes = drain_la_in(dev, args.chunk_size)
        stop_status = ctrl_la_status(dev)
        print("la-stop:", stop_status)
        print("compression:",
              f"policy={stop_status.get('comp_policy_current')}",
              f"raw_frames={stop_status.get('comp_raw_frame_count')}",
              f"rle_frames={stop_status.get('comp_rle_frame_count')}",
              f"auto_raw_forced={stop_status.get('comp_auto_raw_forced_count')}",
              f"bandwidth_forced={stop_status.get('comp_auto_raw_bandwidth_forced_count')}",
              f"pressure_forced={stop_status.get('comp_auto_raw_pressure_forced_count')}",
              f"cooldown={stop_status.get('comp_auto_raw_cooldown_count')}",
              f"rle_attempts={stop_status.get('comp_auto_rle_attempt_count')}",
              f"rle_attempt_total={stop_status.get('comp_rle_attempt_count')}",
              f"rle_early_abort={stop_status.get('comp_rle_early_abort_count')}",
              f"raw_est={stop_status.get('estimated_raw_bytes_per_sec')}",
              f"raw_safe_limit={stop_status.get('auto_raw_safe_limit_bytes_per_sec')}",
              f"raw_pack_impl={stop_status.get('raw_pack_impl')}",
              f"raw_pack_validated={stop_status.get('raw_pack_validated')}",
              f"direct_pack={stop_status.get('raw_direct_pack_avg_us')}/{stop_status.get('raw_direct_pack_max_us')}us",
              f"lut_pack={stop_status.get('raw_lut_pack_avg_us')}/{stop_status.get('raw_lut_pack_max_us')}us",
              f"word_rle_frames={stop_status.get('word_rle_frame_count')}",
              f"word_rle_rle_mask=0x{int(stop_status.get('word_rle_last_rle_mask') or 0):04x}",
              f"word_rle_raw_mask=0x{int(stop_status.get('word_rle_last_raw_mask') or 0):04x}",
              f"word_rle_fallbacks={stop_status.get('word_rle_fallback_count')}",
              f"word_rle_slot={stop_status.get('word_rle_slot_bytes')}",
              f"ratio_x1000={stop_status.get('compression_ratio_x1000')}")
        if drain_reads:
            print(f"drained after stop: {drain_bytes} bytes in {drain_reads} reads")
        usb.util.release_interface(dev, INTERFACE_LA)
    elapsed = args.seconds
    print(rate_line("P4 -> PC LA compressed", total_wire, elapsed))
    if reader.bulk_reads:
        print(f"bulk reads: {reader.bulk_reads}, avg bytes/read: {reader.bulk_bytes / reader.bulk_reads:.1f}, "
              f"avg frames/read: {frames / reader.bulk_reads:.2f}")
    if total_wire:
        print(f"aggregate compression ratio: {total_raw / total_wire:.2f}x over {frames} frames")
    overflow = any(int(stop_status.get(name) or 0) for name in ("rx_overflow", "comp_overflow", "usb_overflow"))
    result_class = la_streaming_result_class(stop_status, capture_error)
    print(
        "capture-result:",
        f"class={result_class}",
        "mode=legacy-normal-streaming",
        f"frames={frames}",
        f"wire_bytes={total_wire}",
        f"raw_bytes={total_raw}",
    )
    if capture_error or overflow:
        print(la_streaming_failure_message(
            stop_status, capture_error or "overflow counters set", args.sample_rate_hz
        ), file=sys.stderr)
        raise SystemExit(2)


def la_capture(args):
    if args.legacy_streaming:
        print("la-capture-route: mode=legacy-normal-streaming")
        return la_capture_legacy_streaming(args)
    print("la-capture-route: mode=product-auto")
    return la_capture_auto(args)


def la_product_capture(args):
    ensure_la_product_artifacts(args)
    policy = prle_product_pair_policy_decision(args, args.active_channels)
    print(
        "la-product-capture:",
        f"storage_bytes={la_product_storage_bytes(args)}",
        f"active_channels={args.active_channels}",
        f"enabled_channel_mask=0x{int(policy.get('enabled_channel_mask') or 0):04x}",
        f"raw_channel_mask=0x{int(policy.get('raw_channel_mask') or 0):04x}",
        ("pair_policy=pending-device-resolve" if prle_channel_policy_requested(args) else
         f"pair_policy={prle_pair_policy_text(policy['raw_mask'], args.active_channels)}"),
        f"policy_reason={policy['reason']}",
        f"mix_default_allowed={policy['mix_default_allowed']}",
        f"channel_rate={policy['channel_rate']}",
        f"trigger={args.trigger}",
    )
    if not prle_channel_policy_requested(args):
        print_prle_pair_policy_guidance(
            policy["sample_rate_hz"], policy["raw_mask"], policy["active_channels"],
            context="product",
        )
    return la_capture_auto(args)


def la_capture_pattern(args):
    dev = find_device(INTERFACE_LA, claim=False, configure=False)
    try:
        ctrl_la_pattern_start(dev, args.pattern_mode, args.pattern_frequency_hz)
        print("pattern-start:", ctrl_la_pattern_info(dev))
        time.sleep(args.pattern_settle_seconds)
        la_capture_legacy_streaming(args)
    finally:
        dev = find_device(INTERFACE_LA, claim=False, configure=False)
        ctrl_la_pattern_stop(dev)
        print("pattern-stop:", ctrl_la_pattern_info(dev))


def la_parlio_rle_psram_bench(args):
    if not 2 <= int(args.active_channels) <= 16:
        raise SystemExit("--active-channels must be 2..16 for this benchmark")
    mode_name = args.mode
    if mode_name == "dedicated":
        mode_name = "copy"
    if mode_name not in LA_PRLE_MODES:
        raise SystemExit(
            "--mode for la-parlio-rle-psram-bench must be copy, "
            "direct-internal-pair, or direct-internal-block"
        )
    mode_value = LA_PRLE_MODES[mode_name]
    direct_payload_bytes = int(args.payload_bytes)
    if mode_value in (LA_PRLE_MODES["direct-internal-pair"],
                      LA_PRLE_MODES["direct-internal-block"]):
        if direct_payload_bytes in (
                8 * 1024 * 1024,
                LA_PRLE_ZC_OLD_PAYLOAD_BYTES,
                LA_PRLE_ZC_PRE_NODE_ALIGN_PAYLOAD_BYTES):
            direct_payload_bytes = LA_PRLE_ZC_PAYLOAD_BYTES
        if (direct_payload_bytes < LA_PRLE_ZC_BLOCK_BYTES or
                direct_payload_bytes > LA_PRLE_ZC_PAYLOAD_BYTES or
                direct_payload_bytes % LA_PRLE_ZC_BLOCK_BYTES):
            raise SystemExit(
                "--payload-bytes for direct-internal PRLE modes must be a "
                f"{LA_PRLE_ZC_BLOCK_BYTES}-byte multiple up to "
                f"{LA_PRLE_ZC_PAYLOAD_BYTES}"
            )
    target_bytes = int(args.target_bytes)
    if target_bytes <= 0:
        target_bytes = int(args.seconds * args.sample_rate_hz * 2)
    target_bytes &= ~127
    if target_bytes <= 0:
        raise SystemExit("--seconds/--target-bytes produced zero target bytes")
    if target_bytes > 0x0FFFFFFF:
        raise SystemExit("--target-bytes is too large for the current control encoding")
    psram_bytes = int(args.psram_buffer_bytes)
    if psram_bytes < 8192:
        raise SystemExit("--psram-buffer-bytes must be at least 8192")
    if args.fake_usb_stream and args.stream_usb:
        raise SystemExit("--fake-usb-stream and --stream-usb are mutually exclusive")
    if args.stream_after_stop and not args.stream_usb:
        raise SystemExit("--stream-after-stop requires --stream-usb")
    host_prle_source_requested = bool(args.stream_usb or args.psram_readback)
    if (args.prle_output or args.sr_output) and not host_prle_source_requested:
        raise SystemExit(
            "--prle-output/--sr-output for this command require "
            "--stream-usb or --psram-readback")
    if args.validate_prle_continuity and not host_prle_source_requested:
        raise SystemExit("--validate-prle-continuity requires --stream-usb or --psram-readback")
    if args.infer_gray_map and not host_prle_source_requested:
        raise SystemExit("--infer-gray-map requires --stream-usb or --psram-readback")
    if trigger_window_requested(args) and not host_prle_source_requested:
        raise SystemExit("--trigger pc/gpio sample search for PRLE requires --stream-usb or --psram-readback")
    if (args.prle_async_stream and
            int(args.stream_chunk_size) == LA_PRLE_DEFAULT_STREAM_CHUNK_SIZE):
        args.stream_chunk_size = LA_PRLE_ASYNC_SAFE_STREAM_CHUNK_SIZE
        if int(args.async_depth) <= 0:
            args.async_depth = LA_PRLE_ASYNC_SAFE_DEPTH
    raw_channel_mask = 0
    enabled_channel_mask = prle_default_enabled_mask(args.active_channels)
    physical_channel_policy = prle_channel_policy_requested(args)
    if prle_channel_policy_requested(args):
        channel_policy = prle_physical_channel_policy(args, args.active_channels)
        enabled_channel_mask = channel_policy["enabled_channel_mask"]
        raw_channel_mask = channel_policy["raw_channel_mask"]
        pair_raw_mask = 0
    else:
        pair_raw_mask = parse_prle_pair_policy(args, args.active_channels)
    product_start = bool(getattr(args, "product_start", False))
    synthetic_mode_name = getattr(args, "synthetic_mode", "all_raw_direct")
    if synthetic_mode_name not in LA_PRLE_SYNTHETIC_MODES:
        raise SystemExit("--synthetic-mode is invalid")
    print(
        "prle-pair-policy:",
        f"source={'product' if product_start else 'bench'}",
        f"active_channels={args.active_channels}",
        f"enabled_channel_mask=0x{enabled_channel_mask:04x}",
        f"raw_channel_mask=0x{raw_channel_mask:04x}",
        ("pair_policy=pending-device-resolve" if physical_channel_policy else
         f"pair_policy={prle_pair_policy_text(pair_raw_mask, args.active_channels)}"),
        f"raw_mask=0x{pair_raw_mask:02x}",
        ("mix_pairs=pending" if physical_channel_policy else
         f"mix_pairs={prle_pair_policy_mix_pair_count(pair_raw_mask, args.active_channels)}"),
        f"synthetic_mode={synthetic_mode_name if not product_start else 'n/a'}",
    )
    if not physical_channel_policy:
        print_prle_pair_policy_guidance(
            args.sample_rate_hz, pair_raw_mask, args.active_channels,
            context="bench",
        )

    dev = find_device(INTERFACE_LA, claim=False, configure=False)
    ctrl_la_raw_mem_set_clock(dev, args.rx_clock, args.rx_clk_gpio,
                              args.rx_sample_edge)
    if physical_channel_policy:
        ctrl_la_prle_bench_config(dev, 10, enabled_channel_mask)
        ctrl_la_prle_bench_config(dev, 11, raw_channel_mask)
    else:
        ctrl_la_prle_bench_config(dev, 1, int(args.active_channels))
    ctrl_la_prle_bench_config(dev, 2, psram_bytes)
    ctrl_la_prle_bench_config(dev, 3, target_bytes)
    ctrl_la_prle_bench_config(dev, 4, mode_value)
    if mode_value in (LA_PRLE_MODES["direct-internal-pair"],
                      LA_PRLE_MODES["direct-internal-block"]):
        ctrl_la_prle_bench_config(dev, 5, direct_payload_bytes)
    ctrl_la_prle_bench_config(dev, 6, 1 if args.cache_counters else 0)
    ctrl_la_prle_bench_config(dev, 7, 1 if args.prle_force_rle else 0)
    ctrl_la_prle_bench_config(dev, 8, 1 if args.prle_force_group_raw else 0)
    if not physical_channel_policy:
        ctrl_la_prle_bench_config(dev, 9, pair_raw_mask)
    if not product_start:
        ctrl_la_prle_bench_config(
            dev, 12, LA_PRLE_SYNTHETIC_MODES[synthetic_mode_name])
    ctrl_la_prle_bench_config(dev, 13, 1 if args.prle_profile_counters else 0)
    if product_start:
        ctrl_la_start(dev, args.sample_rate_hz, args.timeout_ms)
    else:
        ctrl_la_prle_bench_start(dev, args.sample_rate_hz, args.timeout_ms)
    prle_channel_map = ctrl_la_prle_channel_map(dev, args.timeout_ms)
    if int(prle_channel_map.get("error") or 0):
        raise RuntimeError(f"PRLE channel map resolve failed: 0x{int(prle_channel_map['error']):08x}")
    pair_raw_mask = int(prle_channel_map.get("raw_pair_mask") or pair_raw_mask)
    active_channels = int(prle_channel_map.get("active_channels") or args.active_channels)
    print(
        "prle-channel-map:",
        f"version={prle_channel_map.get('map_version')}",
        f"active_channels={active_channels}",
        f"valid_logical=0x{int(prle_channel_map.get('valid_logical_mask') or 0):04x}",
        f"padding_logical=0x{int(prle_channel_map.get('padding_logical_mask') or 0):04x}",
        f"raw_pairs=0x{pair_raw_mask:02x}",
        f"logical_to_physical={prle_channel_map.get('logical_to_physical')}",
    )
    print_prle_pair_policy_guidance(
        args.sample_rate_hz, pair_raw_mask, active_channels,
        context="bench-resolved",
    )

    stream_stats = None
    stream_start = None
    stream_end = None
    stream_eps = [EP_LA_IN0]
    stream_started = False
    prle_decode_info = None
    prle_decode_error = None
    prle_continuity_info = None
    prle_continuity_frame_errors = None
    prle_counter_ber_info = None
    prle_gray_map_info = None
    prle_trigger_info = None
    prle_psram_readback_stats = None
    prle_output_path = args.prle_output or ""
    sr_output_path = args.sr_output or ""
    async_reader = None

    def active_status():
        if async_reader is not None and async_reader.handle is not None:
            return ctrl_la_prle_bench_status_libusb1(
                async_reader.handle, args.timeout_ms)
        return ctrl_la_prle_bench_status(dev, args.timeout_ms)

    def active_bench_stop():
        if async_reader is not None and async_reader.handle is not None:
            ctrl_la_prle_bench_stop_libusb1(async_reader.handle, args.timeout_ms)
        else:
            ctrl_la_prle_bench_stop(dev)

    def active_stream_start():
        if async_reader is not None and async_reader.handle is not None:
            ctrl_la_prle_stream_start_libusb1(
                async_reader.handle, ep_count, args.timeout_ms,
                fake_complete=bool(args.fake_usb_stream))
        else:
            ctrl_la_prle_stream_start(dev, ep_count, args.timeout_ms,
                                      fake_complete=bool(args.fake_usb_stream))

    def active_stream_stop():
        if async_reader is not None and async_reader.handle is not None:
            ctrl_la_prle_stream_stop_libusb1(async_reader.handle, args.timeout_ms)
        else:
            ctrl_la_prle_stream_stop(dev, args.timeout_ms)

    stream_requested = bool(args.stream_usb or args.fake_usb_stream)
    if stream_requested:
        ep_count = max(1, min(int(args.stream_ep_count), 2))
        stream_eps = [EP_LA_IN0] if ep_count == 1 else [EP_LA_IN0, EP_LA_IN1]
        if args.stream_usb:
            capture_blocks = bool(args.prle_output or args.sr_output or
                                  args.validate_prle_continuity or
                                  args.infer_gray_map or
                                  trigger_window_requested(args))
            stream_stats = {
                "bytes": 0,
                "payload_bytes": 0,
                "reads": 0,
                "blocks": 0,
                "bad_headers": 0,
                "sequence_errors": 0,
                "short_reads": 0,
                "payload_complete_blocks": 0,
                "payload_short_blocks": 0,
                "payload_extra_bytes": 0,
                "invalid_payload_lengths": 0,
                "stale_initial_sequences": 0,
                "stale_future_sequences": 0,
                "stale_future_sequence_gap": 1024,
                "require_sequence_zero": False,
                "expect_sequence_zero": True,
                "sequence_started": False,
                "last_sequence": None,
                "block_bytes": int(args.stream_chunk_size),
                "by_ep": {},
                "capture_blocks": capture_blocks,
                "blocks_by_sequence": {},
                "sequences": set(),
                "duplicate_sequences": 0,
                "sorted_sequence_errors": 0,
                "missing_sequences": 0,
                "reassemble_blocks": True,
                "reassembly_by_ep": {},
                "reassembly_pending_bytes": 0,
                "resync_bytes": 0,
                "bad_header_examples": [],
                "missing_sequence_examples": [],
                "chunk_reads": 0,
                "chunk_bytes": 0,
                "async_completed": 0,
                "async_completed_by_ep": {},
                "async_errors": {},
                "async_timeouts": 0,
                "async_pending_high_watermark": 0,
                "async_ordered_high_watermark": 0,
                "predrain_reads": 0,
                "predrain_bytes": 0,
            }
            if args.stream_usb:
                ctrl_la_prle_stream_stop(dev, args.timeout_ms)
                predrain_reads, predrain_bytes = drain_prle_usb_stream(
                    dev, stream_eps, int(args.stream_chunk_size),
                    int(args.stream_timeout_ms))
                stream_stats["predrain_reads"] = predrain_reads
                stream_stats["predrain_bytes"] = predrain_bytes
            if args.prle_async_stream and not args.stream_after_stop:
                async_depth = args.async_depth if args.async_depth > 0 else 4
                reader_cls = (PrleThreadedStreamReader
                              if int(args.stream_chunk_size) <= 512
                              else PrleAsyncStreamReader)
                async_reader = reader_cls(
                    stream_eps, int(args.stream_chunk_size),
                    int(args.stream_timeout_ms), async_depth, stream_stats)
                usb.util.dispose_resources(dev)
                async_reader.start()
        if not args.stream_after_stop:
            active_stream_start()
            stream_start = time.perf_counter()
            stream_started = True

    deadline = time.monotonic() + max(args.seconds + 2.0, 3.0)
    status = active_status()
    if not args.quiet:
        print("la-parlio-rle-psram-start:", status)
    if args.no_active_status_poll:
        bytes_per_sec = max(1, int(args.sample_rate_hz) * 2)
        expected_seconds = target_bytes / bytes_per_sec
        no_poll_deadline = time.monotonic() + max(expected_seconds + 0.25, 0.25)
        if stream_stats is None or (args.stream_after_stop and not stream_started):
            time.sleep(max(expected_seconds + 0.25, 0.25))
        elif async_reader is not None:
            async_reader.pump_until(no_poll_deadline)
        else:
            while time.monotonic() < no_poll_deadline:
                chunks = read_prle_usb_stream_once(
                    dev, stream_eps, int(args.stream_chunk_size),
                    int(args.stream_timeout_ms))
                for ep, data in chunks:
                    update_prle_stream_stats(stream_stats, ep, data)
                if not chunks:
                    time.sleep(0.001)
        status = active_status()
        if not status.get("done") and status.get("active"):
            active_bench_stop()
            time.sleep(0.05)
            status = active_status()
        if stream_started and stream_stats is None:
            active_stream_stop()
            stream_end = time.perf_counter()
            stream_started = False
    while not status.get("done") and time.monotonic() < deadline:
        if stream_stats is None or (args.stream_after_stop and not stream_started):
            time.sleep(0.01)
        elif async_reader is not None:
            async_reader.pump_until(min(time.monotonic() + 0.02, deadline),
                                    parse=False)
        else:
            chunks = read_prle_usb_stream_once(
                dev, stream_eps, int(args.stream_chunk_size),
                int(args.stream_timeout_ms))
            for ep, data in chunks:
                update_prle_stream_stats(stream_stats, ep, data)
            if not chunks:
                time.sleep(0.002)
        status = active_status()
    if not status.get("done") and status.get("active"):
        active_bench_stop()
        time.sleep(0.05)
        status = active_status()

    if stream_requested and args.stream_after_stop and not stream_started:
        if args.prle_async_stream and stream_stats is not None and async_reader is None:
            async_depth = args.async_depth if args.async_depth > 0 else 4
            reader_cls = (PrleThreadedStreamReader
                          if int(args.stream_chunk_size) <= 512
                          else PrleAsyncStreamReader)
            async_reader = reader_cls(
                stream_eps, int(args.stream_chunk_size),
                int(args.stream_timeout_ms), async_depth, stream_stats)
            usb.util.dispose_resources(dev)
            async_reader.start()
        active_stream_start()
        stream_start = time.perf_counter()
        stream_started = True

    if stream_started:
        drain_deadline = time.monotonic() + max(float(args.stream_drain_seconds), 0.1)
        if async_reader is not None:
            async_reader.pump_until(drain_deadline)
            status = active_status()
        elif stream_stats is not None:
            try:
                usb.util.release_interface(dev, INTERFACE_LA)
            except usb.core.USBError:
                pass
            dev = find_device(INTERFACE_LA, claim=True, configure=False)
            while time.monotonic() < drain_deadline:
                chunks = read_prle_usb_stream_once(
                    dev, stream_eps, int(args.stream_chunk_size),
                    int(args.stream_timeout_ms))
                for ep, data in chunks:
                    update_prle_stream_stats(stream_stats, ep, data)
                status = active_status()
                if (not chunks and not status.get("active") and
                        int(status.get("usb_stream_ready_count") or 0) == 0 and
                        int(status.get("usb_stream_inflight_count") or 0) == 0):
                    break
                if not chunks:
                    time.sleep(0.002)
        else:
            while time.monotonic() < drain_deadline:
                status = active_status()
                if (not status.get("active") and
                        int(status.get("usb_stream_ready_count") or 0) == 0 and
                        int(status.get("usb_stream_inflight_count") or 0) == 0):
                    break
                time.sleep(0.002)
        active_stream_stop()
        stream_end = time.perf_counter()
        status = active_status()
        if stream_stats is not None:
            if async_reader is not None:
                async_reader.close()
                async_reader = None
            finalize_prle_stream_stats(stream_stats)
            if args.prle_output:
                prle_output_path = write_prle_raw_blocks(
                    args.prle_output, stream_stats["blocks_by_sequence"])
            logic = None
            if (args.sr_output or args.validate_prle_continuity or
                    args.infer_gray_map or trigger_window_requested(args)):
                decode_strict = (
                    not args.infer_gray_map and
                    int(stream_stats.get("missing_sequences") or 0) == 0 and
                    int(stream_stats.get("sorted_sequence_errors") or 0) == 0
                )
                try:
                    logic, prle_decode_info = decode_prle_blocks_to_sigrok_logic(
                        stream_stats["blocks_by_sequence"],
                        strict=decode_strict,
                        channel_map=prle_channel_map)
                except RuntimeError as exc:
                    prle_decode_error = str(exc)
                    logic = None
                    prle_decode_info = None
            if args.sr_output and logic is not None:
                sample_rate = (prle_decode_info["sample_rate_hz"] or
                               int(args.sample_rate_hz))
                sr_output_path = write_sigrok_sr(args.sr_output, logic,
                                                 sample_rate, 16)
                rc = run_sigrok_decoder(sr_output_path, args.sigrok_decode)
                if rc:
                    raise SystemExit(rc)
            if (args.validate_prle_continuity or args.infer_gray_map or
                    trigger_window_requested(args)):
                if logic is not None:
                    words = list(iter_sigrok_logic_words(logic))
            if trigger_window_requested(args) and logic is not None:
                trigger_base = sr_output_path or prle_output_path or (
                    f"capture/prle_trigger_ch{args.trigger_channel}_"
                    f"{int(args.sample_rate_hz) // 1000}k_"
                    f"{time.strftime('%Y%m%d_%H%M%S')}.prle"
                )
                prle_trigger_info = write_trigger_window_outputs_from_words(
                    words,
                    status,
                    args,
                    waveform_output_path(trigger_base),
                    "prle-decoded-logic",
                    sample_offset=0,
                )
            if args.validate_prle_continuity and logic is not None:
                counter_mask = resolve_counter_mask(args, prle_channel_map)
                prle_continuity_info = validate_prle_continuity_words(
                    words,
                    args.counter_kind,
                    discard_samples=max(0, int(args.discard_samples)),
                    bit_mask=counter_mask,
                    max_repeat=max(1, int(args.counter_max_repeat)),
                )
                prle_counter_ber_info = validate_counter_ber_words(
                    words,
                    args.counter_kind,
                    discard_samples=max(0, int(args.discard_samples)),
                    bit_mask=counter_mask,
                )
                prle_continuity_frame_errors = annotate_prle_continuity_errors(
                    prle_continuity_info,
                    prle_decode_info.get("frame_infos", []) if prle_decode_info else [],
                )
            if args.infer_gray_map and logic is not None:
                if args.counter_kind != "gray16":
                    raise SystemExit("--infer-gray-map currently requires --counter-kind gray16")
                prle_gray_map_info = infer_gray16_bit_map(
                    words,
                    discard_samples=max(0, int(args.discard_samples)),
                    max_samples=max(64, int(args.infer_gray_map_samples)),
                )

    if args.psram_readback:
        readback_blocks, prle_psram_readback_stats = read_prle_psram_blocks(
            dev, status, args.timeout_ms)
        print(
            "prle-psram-readback:",
            f"blocks={prle_psram_readback_stats['read_blocks']}/"
            f"{prle_psram_readback_stats['requested_blocks']}",
            f"bytes={prle_psram_readback_stats['bytes']}",
            f"payload={prle_psram_readback_stats['payload_bytes']}",
            f"bad_headers={prle_psram_readback_stats['bad_headers']}",
            f"invalid_lengths={prle_psram_readback_stats['invalid_lengths']}",
            f"short_blocks={prle_psram_readback_stats['short_blocks']}",
            f"duplicates={prle_psram_readback_stats['duplicate_sequences']}",
            f"seq={prle_psram_readback_stats['first_sequence']}.."
            f"{prle_psram_readback_stats['last_sequence']}",
            f"seq_errors={prle_psram_readback_stats['sequence_errors']}",
            f"missing={prle_psram_readback_stats['missing_sequences']}",
        )
        if args.prle_output and readback_blocks:
            prle_output_path = write_prle_raw_blocks(
                args.prle_output, readback_blocks)
            print("prle-psram-readback-file:", f"prle={prle_output_path}")

        readback_logic = None
        readback_decode_info = None
        if (readback_blocks and
                (args.sr_output or args.validate_prle_continuity or
                 args.infer_gray_map or trigger_window_requested(args))):
            readback_logic, readback_decode_info = decode_prle_blocks_to_sigrok_logic(
                readback_blocks,
                strict=not args.infer_gray_map,
                channel_map=prle_channel_map)
            print(
                "prle-readback-decode:",
                f"blocks={readback_decode_info['blocks']}",
                f"frames={readback_decode_info['frames']}",
                f"samples={readback_decode_info['samples']}",
                f"sample_rate={readback_decode_info['sample_rate_hz']}",
                f"frame_seq_errors={len(readback_decode_info.get('frame_sequence_errors', []))}",
                f"sr_output={sr_output_path}",
                f"prle_output={prle_output_path}",
            )
            frame_infos = readback_decode_info.get("frame_infos", [])
            if frame_infos:
                preview_frames = frame_infos[:8]
                frame_text = ";".join(
                    "seq={frame_sequence} block={block_sequence}:{block_idx} "
                    "samples={sample_base}-{sample_end} count={sample_count} "
                    "obs={bytes_observed} raw={raw_bytes_encoded} "
                    "first=0x{first_word:04x} last=0x{last_word:04x}".format(
                        **dict(info,
                               first_word=int(info.get("first_word") or 0),
                               last_word=int(info.get("last_word") or 0)))
                    for info in preview_frames)
                print("prle-readback-frame-map:", frame_text)

        if readback_logic is not None and args.sr_output:
            sample_rate = (readback_decode_info["sample_rate_hz"] or
                           int(args.sample_rate_hz))
            sr_output_path = write_sigrok_sr(args.sr_output, readback_logic,
                                             sample_rate, 16)
            rc = run_sigrok_decoder(sr_output_path, args.sigrok_decode)
            if rc:
                raise SystemExit(rc)

        if (readback_logic is not None and
                (args.validate_prle_continuity or args.infer_gray_map or
                 trigger_window_requested(args))):
            readback_words = list(iter_sigrok_logic_words(readback_logic))
            if trigger_window_requested(args):
                trigger_base = sr_output_path or prle_output_path or (
                    f"capture/prle_psram_trigger_ch{args.trigger_channel}_"
                    f"{int(args.sample_rate_hz) // 1000}k_"
                    f"{time.strftime('%Y%m%d_%H%M%S')}.prle"
                )
                prle_trigger_info = write_trigger_window_outputs_from_words(
                    readback_words,
                    status,
                    args,
                    waveform_output_path(trigger_base),
                    "prle-psram-readback",
                    sample_offset=0,
                )
                status["host_trigger_info"] = prle_trigger_info
            if args.validate_prle_continuity:
                counter_mask = resolve_counter_mask(args, prle_channel_map)
                prle_continuity_info = validate_prle_continuity_words(
                    readback_words,
                    args.counter_kind,
                    discard_samples=max(0, int(args.discard_samples)),
                    bit_mask=counter_mask,
                    max_repeat=max(1, int(args.counter_max_repeat)),
                )
                prle_counter_ber_info = validate_counter_ber_words(
                    readback_words,
                    args.counter_kind,
                    discard_samples=max(0, int(args.discard_samples)),
                    bit_mask=counter_mask,
                )
                prle_continuity_frame_errors = annotate_prle_continuity_errors(
                    prle_continuity_info,
                    readback_decode_info.get("frame_infos", []) if readback_decode_info else [],
                )
                print(
                    "prle-continuity:",
                    f"kind={prle_continuity_info['kind']}",
                    f"ok={int(prle_continuity_info['ok'])}",
                    f"mask=0x{int(prle_continuity_info.get('bit_mask', 0xffff)):04x}",
                    f"low_contiguous={int(bool(prle_continuity_info.get('low_contiguous')))}",
                    f"width={int(prle_continuity_info.get('low_contiguous_width') or 0)}",
                    f"max_repeat={int(prle_continuity_info.get('max_repeat') or 1)}",
                    f"samples={prle_continuity_info['total_samples']}",
                    f"checked={prle_continuity_info['checked_samples']}",
                    f"bad={prle_continuity_info['bad_count']}",
                    f"duplicates={prle_continuity_info['duplicate_count']}",
                    f"jumps={prle_continuity_info['jump_count']}",
                    f"gray_hamming_bad={prle_continuity_info['gray_hamming_bad_count']}",
                    f"binary_step_bad={prle_continuity_info.get('binary_step_bad_count', 0)}",
                    f"transition_mask=0x{prle_continuity_info['transition_mask']:04x}",
                    f"missing_required=0x{prle_continuity_info['missing_required_transition_mask']:04x}",
                    f"masked_moved={int(bool(prle_continuity_info.get('all_masked_channels_moved')))}",
                    f"preview={','.join(prle_continuity_info['preview_hex'][:8])}",
                )
                if prle_continuity_frame_errors:
                    print("prle-continuity-frame-errors:",
                          prle_continuity_frame_errors[:8])
                print(
                    "prle-ber:",
                    f"kind={prle_counter_ber_info['kind']}",
                    f"ok={int(prle_counter_ber_info['ok'])}",
                    f"mask=0x{int(prle_counter_ber_info['bit_mask']):04x}",
                    f"phase=0x{int(prle_counter_ber_info['phase']):04x}",
                    f"phase_support={prle_counter_ber_info['phase_support_count']}/"
                    f"{prle_counter_ber_info['phase_probe_count']}",
                    f"samples={prle_counter_ber_info['checked_samples']}",
                    f"sample_errors={prle_counter_ber_info['sample_error_count']}",
                    f"bit_errors={prle_counter_ber_info['bit_error_count']}/"
                    f"{prle_counter_ber_info['total_bits']}",
                    f"ber={prle_counter_ber_info['bit_error_rate']:.3e}",
                    f"ber_ppm={prle_counter_ber_info['bit_error_rate_ppm']}",
                )
                if prle_counter_ber_info.get("errors"):
                    print("prle-ber-first-errors:",
                          prle_counter_ber_info["errors"][:8])
                status["host_prle_continuity"] = prle_continuity_info
                status["host_prle_counter_ber"] = prle_counter_ber_info
            if args.infer_gray_map:
                if args.counter_kind != "gray16":
                    raise SystemExit("--infer-gray-map currently requires --counter-kind gray16")
                prle_gray_map_info = infer_gray16_bit_map(
                    readback_words,
                    discard_samples=max(0, int(args.discard_samples)),
                    max_samples=max(64, int(args.infer_gray_map_samples)),
                )
                status["host_prle_gray_map"] = prle_gray_map_info
        status["host_prle_psram_readback"] = prle_psram_readback_stats

    status["host_prle_channel_map"] = prle_channel_map
    summary_decode_info = prle_decode_info or readback_decode_info
    if summary_decode_info is not None:
        frame_errors = list(summary_decode_info.get("frame_sequence_errors") or [])
        status["host_prle_decode"] = {
            "blocks": int(summary_decode_info.get("blocks") or 0),
            "frames": int(summary_decode_info.get("frames") or 0),
            "samples": int(summary_decode_info.get("samples") or 0),
            "sample_rate_hz": int(summary_decode_info.get("sample_rate_hz") or 0),
            "frame_sequence_error_count": len(frame_errors),
            "frame_sequence_errors": frame_errors[:8],
        }
    if prle_decode_error is not None:
        status["host_prle_decode_error"] = prle_decode_error
    print("la-parlio-rle-psram-stop:", status)
    print(
        "prle-summary:",
        f"sample_rate={hz3(status.get('sample_rate_hz'))}",
        f"active_channels={status.get('active_channels')}",
        f"target={status.get('target_bytes')}",
        f"observed={status.get('bytes_observed')}",
        f"copied={status.get('bytes_copied')}",
        f"encoded_raw={status.get('raw_bytes_encoded')}",
        f"written={status.get('bytes_written')}",
        f"observed_rate={rate3(status.get('observed_bytes_per_sec'))}",
        f"encoded_rate={rate3(status.get('encoded_bytes_per_sec'))}",
        f"written_rate={rate3(status.get('written_bytes_per_sec'))}",
    )
    print(
        "prle-direct:",
        f"mode={status.get('direct_mode')}",
        f"payload={status.get('direct_payload_bytes')}",
        f"block={status.get('direct_block_bytes')}x"
        f"{status.get('direct_block_count')}",
        f"completed/encoded={status.get('direct_completed_blocks')}/"
        f"{status.get('direct_encoded_blocks')}",
        f"overwrite_risk={status.get('direct_overwrite_risk_count')}",
        f"edata_oor={status.get('direct_edata_out_of_range_count')}",
        f"origin={status.get('direct_origin_valid')}:"
        f"{status.get('direct_origin_offset')}",
        f"last_submit={status.get('direct_last_submit_offset')}",
        f"dma2d_count={status.get('dma2d_write_count')}",
        f"dma2d_avg/max={status.get('dma2d_write_avg_us')}/"
        f"{status.get('dma2d_write_max_us')}us",
        f"dma2d_err=0x{int(status.get('dma2d_last_error') or 0):08x}",
    )
    worker_route_text = (
        f"routed={status.get('direct_block_worker0_routed')}/"
        f"{status.get('direct_block_worker1_routed')} "
        f"pending={status.get('direct_block_worker0_pending')}/"
        f"{status.get('direct_block_worker1_pending')} "
        f"qhwm={status.get('direct_block_worker0_queue_high_watermark')}/"
        f"{status.get('direct_block_worker1_queue_high_watermark')}"
    )
    print(
        "prle-block-workers:",
        f"workers={status.get('direct_block_worker_count')}",
        f"active={status.get('direct_block_worker_active_count')}",
        f"blocks={status.get('direct_block_worker0_blocks')}/"
        f"{status.get('direct_block_worker1_blocks')}",
        worker_route_text,
        f"consumed={status.get('direct_block_worker0_consumed')}/"
        f"{status.get('direct_block_worker1_consumed')}",
        f"total0={status.get('direct_block_worker0_avg_us')}/"
        f"{status.get('direct_block_worker0_max_us')}us",
        f"total1={status.get('direct_block_worker1_avg_us')}/"
        f"{status.get('direct_block_worker1_max_us')}us",
        f"enc0={status.get('direct_block_worker0_encode_avg_us')}/"
        f"{status.get('direct_block_worker0_encode_max_us')}us",
        f"enc1={status.get('direct_block_worker1_encode_avg_us')}/"
        f"{status.get('direct_block_worker1_encode_max_us')}us",
        f"psram={status.get('direct_block_psram_avg_us')}/"
        f"{status.get('direct_block_psram_max_us')}us",
        f"msync={status.get('direct_block_msync_avg_us')}/"
        f"{status.get('direct_block_msync_max_us')}us",
        f"alloc_fail={status.get('direct_block_alloc_fail_count')}",
        f"frames={status.get('direct_block_frame_count')}",
    )
    print(
        "prle-overflow:",
        f"raw={status.get('raw_overflow')}",
        f"encode={status.get('encode_overflow')}",
        f"psram={status.get('psram_overflow')}",
        f"late_cb={status.get('late_callback_count')}",
        f"queue_high={status.get('raw_queue_high_watermark')}/"
        f"{status.get('raw_block_count')}",
        f"callbacks={status.get('partial_callback_count')}",
        f"partial={status.get('partial_min_bytes')}/"
        f"{status.get('partial_avg_bytes')}/"
        f"{status.get('partial_max_bytes')}B",
    )
    print(
        "prle-encode:",
        f"frames={status.get('frame_count')}",
        f"rle_frames={status.get('rle_frame_count')}",
        f"raw_frames={status.get('raw_frame_count')}",
        f"rle_mask=0x{int(status.get('last_rle_mask') or 0):04x}",
        f"raw_mask=0x{int(status.get('last_raw_mask') or 0):04x}",
        f"frame_min/avg/max={status.get('min_frame_bytes')}/"
        f"{status.get('avg_frame_bytes')}/"
        f"{status.get('max_frame_bytes')}B",
        f"ratio_x1000={status.get('compression_ratio_x1000')}",
        f"encode_avg/max={status.get('encode_avg_us')}/"
        f"{status.get('encode_max_us')}us",
        f"psram_avg/max={status.get('psram_write_avg_us')}/"
        f"{status.get('psram_write_max_us')}us",
        f"total_avg/max={status.get('total_avg_us')}/"
        f"{status.get('total_max_us')}us",
    )
    print(
        "prle-hot:",
        f"cpu={status.get('hot_tick_cpu_hz')}Hz",
        f"ticks={status.get('hot_tick_ring_count')}@"
        f"{status.get('hot_tick_ring_write_index')}",
        f"interval={status.get('hot_block_interval_us')}us",
        f"isr_q={status.get('hot_isr_direct_queue_avg_us')}/"
        f"{status.get('hot_isr_direct_queue_max_us')}us",
        f"raw_msync={status.get('hot_raw_msync_avg_us')}/"
        f"{status.get('hot_raw_msync_max_us')}us",
        f"pair={status.get('hot_pair_encode_avg_us')}/"
        f"{status.get('hot_pair_encode_max_us')}us",
        f"local={status.get('hot_pair_local_avg_us')}/"
        f"{status.get('hot_pair_local_max_us')}us",
        f"wait={status.get('hot_pair_wait_avg_us')}/"
        f"{status.get('hot_pair_wait_max_us')}us",
    )
    print(
        "prle-hot-backend:",
        f"compact={status.get('hot_frame_compact_avg_us')}/"
        f"{status.get('hot_frame_compact_max_us')}us",
        f"append={status.get('hot_append_avg_us')}/"
        f"{status.get('hot_append_max_us')}us",
        f"stage_acq={status.get('hot_stage_acquire_avg_us')}/"
        f"{status.get('hot_stage_acquire_max_us')}us",
        f"stage_copy={status.get('hot_stage_copy_avg_us')}/"
        f"{status.get('hot_stage_copy_max_us')}us",
        f"finalize={status.get('hot_stage_finalize_avg_us')}/"
        f"{status.get('hot_stage_finalize_max_us')}us",
        f"writer={status.get('hot_psram_writer_avg_us')}/"
        f"{status.get('hot_psram_writer_max_us')}us",
        f"usb_submit={status.get('hot_usb_submit_avg_us')}/"
        f"{status.get('hot_usb_submit_max_us')}us",
    )
    print(
        "prle-hot-ratio:",
        f"total/interval={status.get('hot_total_over_interval_x1000')}",
        f"encode/interval={status.get('hot_encode_over_interval_x1000')}",
        f"append/interval={status.get('hot_append_over_interval_x1000')}",
        f"worker={status.get('hot_pair_worker_enabled')}",
        f"worker_timeouts={status.get('hot_pair_worker_timeout_count')}",
        f"stage_acq_fail={status.get('hot_stage_acquire_fail_count')}",
    )
    print(
        "prle-entropy:",
        f"force_rle={int(args.prle_force_rle)}",
        f"force_group_raw={int(args.prle_force_group_raw)}",
        f"pair_policy={prle_pair_policy_text(int(status.get('pair_policy_raw_mask') or pair_raw_mask), status.get('active_channels') or args.active_channels)}",
        f"policy_raw_mask=0x{int(status.get('pair_policy_raw_mask') or 0):02x}",
        f"policy_mix_mask=0x{int(status.get('pair_policy_mix_mask') or 0):02x}",
        f"last_entropy_raw=0x{int(status.get('last_entropy_raw_mask') or 0):02x}",
        f"last_user_raw=0x{int(status.get('last_user_raw_mask') or 0):02x}",
        f"sample_words={status.get('entropy_precheck_sample_words')}",
        f"threshold={status.get('entropy_precheck_ratio_num')}/"
        f"{status.get('entropy_precheck_ratio_den')}",
        f"checks={status.get('entropy_precheck_count')}",
        f"raw_forced={status.get('entropy_precheck_raw_forced_count')}",
        f"rle_allowed={status.get('entropy_precheck_rle_allowed_count')}",
        f"avg/max={status.get('entropy_precheck_avg_us')}/"
        f"{status.get('entropy_precheck_max_us')}us",
    )
    print(
        "prle-rle-profile:",
        f"rle_emit={status.get('profile_pair_rle_emit_count')} "
        f"{status.get('profile_pair_rle_emit_avg_us')}/"
        f"{status.get('profile_pair_rle_emit_max_us')}us",
        f"rle_abort={status.get('profile_pair_rle_abort_count')}",
        f"raw_emit={status.get('profile_pair_raw_emit_count')} "
        f"{status.get('profile_pair_raw_emit_avg_us')}/"
        f"{status.get('profile_pair_raw_emit_max_us')}us",
        f"raw_entropy={status.get('profile_pair_raw_entropy_count')}",
        f"group_raw={status.get('profile_group_raw_fast_count')}",
        f"compact_moves={status.get('profile_compact_memmove_count')}",
        f"compact_bytes={status.get('profile_compact_memmove_bytes')}",
    )
    if int(status.get("cache_counter_enabled") or 0) or args.cache_counters:
        print(
            "prle-cache:",
            f"enabled={status.get('cache_counter_enabled')}",
            f"overflow={status.get('cache_counter_overflow_count')}",
            "format=label:count l1=hit/miss/hit_x1000 "
            "l2=hit/miss/hit_x1000 ext_rd/wr",
        )
        for prefix, label in (
            ("entropy", "entropy"),
            ("rle_emit", "rle"),
            ("raw_emit", "raw"),
            ("stage_copy", "stage_copy"),
            ("psram_writer", "psram_writer"),
            ("final_msync", "final_msync"),
            ("group_raw_append", "group_raw"),
        ):
            print("prle-cache-scope:", prle_cache_scope_line(status, prefix, label))
    full_stop_reason = int(status.get("psram_full_stop_reason") or 0)
    full_stop_count_label = (
        "raw_pending" if full_stop_reason == 2 else "psram_free")
    print(
        "prle-memory:",
        f"psram_ring={status.get('psram_buffer_bytes')}",
        f"block={status.get('psram_block_bytes')}x"
        f"{status.get('psram_block_count')}",
        f"block_header={status.get('psram_block_header_bytes')}",
        f"block_payload={status.get('psram_block_payload_bytes')}",
        f"block_pos={status.get('psram_block_write_index')}:"
        f"{status.get('psram_segment_offset')}",
        f"ready/free/filling={status.get('psram_block_ready_count')}/"
        f"{status.get('psram_block_free_count')}/"
        f"{status.get('psram_block_filling')}",
        f"finalized={status.get('psram_block_finalized_count')}",
        f"splits={status.get('psram_block_frame_split_count')}",
        f"pad={status.get('psram_block_padding_bytes')}",
        f"block_overflow={status.get('psram_block_overflow_count')}",
        f"full_stop={status.get('psram_full_stop_requested')}/"
        f"{status.get('psram_full_stop_reason')}"
        f"({LA_PRLE_FULL_STOP_REASONS.get(int(status.get('psram_full_stop_reason') or 0), 'unknown')})",
        f"full_stop_threshold={status.get('psram_full_stop_threshold_blocks')}",
        f"full_stop_{full_stop_count_label}/ready/inflight={status.get('psram_full_stop_free_count')}/"
        f"{status.get('psram_full_stop_ready_count')}/"
        f"{status.get('psram_full_stop_inflight_count')}",
        f"full_stop_seq/block={status.get('psram_full_stop_sequence_low')}/"
        f"{status.get('psram_full_stop_block_index')}",
        f"header_writes/errors={status.get('psram_block_header_write_count')}/"
        f"{status.get('psram_block_header_error_count')}",
        f"last_seq={status.get('psram_block_last_sequence_low')}",
        f"last_payload={status.get('psram_block_last_payload_bytes')}",
    )
    print(
        "prle-memory-legacy:",
        f"segment={status.get('psram_segment_bytes')}x"
        f"{status.get('psram_segment_count')}",
        f"segment_pos={status.get('psram_segment_index')}:"
        f"{status.get('psram_segment_offset')}",
        f"segment_advances={status.get('psram_segment_advance_count')}",
        f"segment_pad={status.get('psram_segment_pad_bytes')}",
        f"offset={status.get('psram_write_offset')}",
        f"wraps={status.get('psram_wrap_count')}",
        f"checksum=0x{int(status.get('checksum') or 0):08x}",
        f"internal_free/largest={status.get('internal_free_bytes')}/"
        f"{status.get('internal_largest_free_block')}",
        f"psram_free/largest={status.get('psram_free_bytes')}/"
        f"{status.get('psram_largest_free_block')}",
        f"last_error=0x{int(status.get('last_error') or 0):08x}",
    )
    print(
        "prle-usb-stream:",
        f"fake={1 if args.fake_usb_stream else 0}",
        f"active={status.get('usb_stream_active')}",
        f"eps={status.get('usb_stream_ep_count')}",
        f"submit/complete={status.get('usb_stream_submit_count')}/"
        f"{status.get('usb_stream_complete_count')}",
        f"ready/inflight={status.get('usb_stream_ready_count')}/"
        f"{status.get('usb_stream_inflight_count')}",
        f"claim/xfer/stale={status.get('usb_stream_claim_fail_count')}/"
        f"{status.get('usb_stream_xfer_fail_count')}/"
        f"{status.get('usb_stream_stale_complete_count')}",
        f"completed={status.get('usb_stream_bytes_completed')}",
        f"rate={rate3(status.get('usb_stream_bytes_per_sec'))}",
        f"cache_sync={status.get('usb_stream_cache_sync_avg_us')}/"
        f"{status.get('usb_stream_cache_sync_max_us')}us",
        f"err=0x{int(status.get('usb_stream_last_error') or 0):08x}",
        f"seq_ready={status.get('prle_seq_ready_count')}:"
        f"{status.get('prle_seq_ready_first_low')}.."
        f"{status.get('prle_seq_ready_last_low')}/"
        f"miss{status.get('prle_seq_ready_missing_count')}/"
        f"err{status.get('prle_seq_ready_error_count')}/"
        f"dup{status.get('prle_seq_ready_duplicate_count')}",
        f"seq_submit={status.get('prle_seq_submit_count')}:"
        f"{status.get('prle_seq_submit_first_low')}.."
        f"{status.get('prle_seq_submit_last_low')}/"
        f"miss{status.get('prle_seq_submit_missing_count')}/"
        f"err{status.get('prle_seq_submit_error_count')}/"
        f"dup{status.get('prle_seq_submit_duplicate_count')}",
        f"seq_complete={status.get('prle_seq_complete_count')}:"
        f"{status.get('prle_seq_complete_first_low')}.."
        f"{status.get('prle_seq_complete_last_low')}/"
        f"miss{status.get('prle_seq_complete_missing_count')}/"
        f"err{status.get('prle_seq_complete_error_count')}/"
        f"dup{status.get('prle_seq_complete_duplicate_count')}",
        f"inflight_seq={status.get('usb_stream_inflight_seq0_low')}/"
        f"{status.get('usb_stream_inflight_seq1_low')}",
    )
    if stream_stats is not None:
        elapsed = max((stream_end or time.perf_counter()) - (stream_start or time.perf_counter()), 1e-9)
        ep_bytes = ",".join(
            f"0x{ep:02x}:{count}" for ep, count in sorted(stream_stats["by_ep"].items()))
        async_ep = stream_stats.get("async_completed_by_ep") or {}
        async_ep_text = ",".join(
            f"0x{ep:02x}:{count}" for ep, count in sorted(async_ep.items()))
        print(
            "prle-usb-host:",
            rate_line("payload", stream_stats["bytes"], elapsed),
            f"reads={stream_stats['reads']}",
            f"chunks={stream_stats.get('chunk_reads', stream_stats['reads'])}",
            f"blocks={stream_stats['blocks']}",
            f"payload_bytes={stream_stats['payload_bytes']}",
            f"short_reads={stream_stats['short_reads']}",
            f"bad_headers={stream_stats['bad_headers']}",
            f"payload_complete={stream_stats['payload_complete_blocks']}",
            f"payload_short={stream_stats['payload_short_blocks']}",
            f"payload_extra_bytes={stream_stats['payload_extra_bytes']}",
            f"invalid_lengths={stream_stats['invalid_payload_lengths']}",
            f"seqs={len(stream_stats.get('sequences', ()))}",
            f"missing_sequences={stream_stats.get('missing_sequences', 0)}",
            f"resync_bytes={stream_stats.get('resync_bytes', 0)}",
            f"stale_initial={stream_stats['stale_initial_sequences']}",
            f"stale_future={stream_stats['stale_future_sequences']}",
            f"sequence_errors={stream_stats['sequence_errors']}",
            f"sorted_sequence_errors={stream_stats['sorted_sequence_errors']}",
            f"duplicates={stream_stats['duplicate_sequences']}",
            f"last_sequence={stream_stats['last_sequence']}",
            f"by_ep={ep_bytes}",
            f"async={int(args.prle_async_stream)}",
            f"async_completed={stream_stats.get('async_completed', 0)}",
            f"async_by_ep={async_ep_text}",
            f"async_errors={stream_stats.get('async_errors', {})}",
            f"async_timeouts={stream_stats.get('async_timeouts', 0)}",
            f"async_qhwm={stream_stats.get('async_pending_high_watermark', 0)}",
            f"async_order_hwm={stream_stats.get('async_ordered_high_watermark', 0)}",
            f"predrain={stream_stats.get('predrain_reads', 0)}/"
            f"{stream_stats.get('predrain_bytes', 0)}B",
            f"reassembly_pending={stream_stats.get('reassembly_pending_bytes', 0)}",
        )
        if stream_stats.get("bad_header_examples"):
            print("prle-usb-host-bad-examples:", stream_stats["bad_header_examples"])
        if stream_stats.get("missing_sequence_examples"):
            print("prle-usb-host-missing-examples:",
                  stream_stats["missing_sequence_examples"])
        status["host_prle_stream_stats"] = {
            "bytes": int(stream_stats.get("bytes") or 0),
            "payload_bytes": int(stream_stats.get("payload_bytes") or 0),
            "reads": int(stream_stats.get("reads") or 0),
            "chunk_reads": int(stream_stats.get("chunk_reads") or 0),
            "blocks": int(stream_stats.get("blocks") or 0),
            "bad_headers": int(stream_stats.get("bad_headers") or 0),
            "sequence_errors": int(stream_stats.get("sequence_errors") or 0),
            "sorted_sequence_errors": int(stream_stats.get("sorted_sequence_errors") or 0),
            "missing_sequences": int(stream_stats.get("missing_sequences") or 0),
            "duplicate_sequences": int(stream_stats.get("duplicate_sequences") or 0),
            "invalid_payload_lengths": int(stream_stats.get("invalid_payload_lengths") or 0),
            "short_reads": int(stream_stats.get("short_reads") or 0),
            "resync_bytes": int(stream_stats.get("resync_bytes") or 0),
            "last_sequence": stream_stats.get("last_sequence"),
            "by_ep": {f"0x{int(ep):02x}": int(count)
                      for ep, count in (stream_stats.get("by_ep") or {}).items()},
            "async_completed": int(stream_stats.get("async_completed") or 0),
            "async_completed_by_ep": {
                f"0x{int(ep):02x}": int(count)
                for ep, count in (stream_stats.get("async_completed_by_ep") or {}).items()
            },
            "async_errors": dict(stream_stats.get("async_errors") or {}),
            "async_timeouts": int(stream_stats.get("async_timeouts") or 0),
            "async_pending_high_watermark": int(stream_stats.get("async_pending_high_watermark") or 0),
            "async_ordered_high_watermark": int(stream_stats.get("async_ordered_high_watermark") or 0),
            "reassembly_pending_bytes": int(stream_stats.get("reassembly_pending_bytes") or 0),
            "missing_sequence_examples": list(stream_stats.get("missing_sequence_examples") or []),
        }
        if prle_decode_info is not None:
            print(
                "prle-decode:",
                f"blocks={prle_decode_info['blocks']}",
                f"frames={prle_decode_info['frames']}",
                f"samples={prle_decode_info['samples']}",
                f"sample_rate={prle_decode_info['sample_rate_hz']}",
                f"frame_seq_errors={len(prle_decode_info.get('frame_sequence_errors', []))}",
                f"sr_output={sr_output_path}",
                f"prle_output={prle_output_path}",
            )
            if prle_decode_info.get("frame_sequence_errors"):
                print("prle-decode-frame-sequence-errors:",
                      prle_decode_info["frame_sequence_errors"][:8])
            frame_infos = prle_decode_info.get("frame_infos", [])
            if frame_infos:
                preview_frames = frame_infos[:8]
                frame_text = ";".join(
                    "seq={frame_sequence} block={block_sequence}:{block_idx} "
                    "samples={sample_base}-{sample_end} count={sample_count} "
                    "obs={bytes_observed} raw={raw_bytes_encoded} "
                    "first=0x{first_word:04x} last=0x{last_word:04x}".format(
                        **dict(info,
                               first_word=int(info.get("first_word") or 0),
                               last_word=int(info.get("last_word") or 0)))
                    for info in preview_frames)
                print("prle-frame-map:", frame_text)
        if prle_trigger_info is not None:
            status["host_trigger_info"] = prle_trigger_info
            print(
                "prle-trigger:",
                f"ok={int(bool(prle_trigger_info.get('ok')))}",
                f"mode={prle_trigger_info.get('trigger_mode')}",
                f"channel={prle_trigger_info.get('trigger_channel')}",
                f"edge={prle_trigger_info.get('edge')}",
                f"sample={prle_trigger_info.get('trigger_sample_index')}",
                f"window={prle_trigger_info.get('window_start_sample')}.."
                f"{prle_trigger_info.get('window_end_sample')}",
                f"sr={prle_trigger_info.get('sr_output')}",
                f"dsl={prle_trigger_info.get('dsl_output')}",
            )
        if prle_continuity_info is not None:
            print(
                "prle-continuity:",
                f"kind={prle_continuity_info['kind']}",
                f"ok={int(prle_continuity_info['ok'])}",
                f"mask=0x{int(prle_continuity_info.get('bit_mask', 0xffff)):04x}",
                f"low_contiguous={int(bool(prle_continuity_info.get('low_contiguous')))}",
                f"width={int(prle_continuity_info.get('low_contiguous_width') or 0)}",
                f"max_repeat={int(prle_continuity_info.get('max_repeat') or 1)}",
                f"samples={prle_continuity_info['total_samples']}",
                f"checked={prle_continuity_info['checked_samples']}",
                f"bad={prle_continuity_info['bad_count']}",
                f"duplicates={prle_continuity_info['duplicate_count']}",
                f"jumps={prle_continuity_info['jump_count']}",
                f"gray_hamming_bad={prle_continuity_info['gray_hamming_bad_count']}",
                f"binary_step_bad={prle_continuity_info.get('binary_step_bad_count', 0)}",
                f"transition_mask=0x{prle_continuity_info['transition_mask']:04x}",
                f"missing_required=0x{prle_continuity_info['missing_required_transition_mask']:04x}",
                f"masked_moved={int(bool(prle_continuity_info.get('all_masked_channels_moved')))}",
                f"preview={','.join(prle_continuity_info['preview_hex'][:8])}",
            )
            if prle_continuity_frame_errors:
                print("prle-continuity-frame-errors:",
                      prle_continuity_frame_errors[:8])
            status["host_prle_continuity"] = prle_continuity_info
        if prle_counter_ber_info is not None:
            print(
                "prle-ber:",
                f"kind={prle_counter_ber_info['kind']}",
                f"ok={int(prle_counter_ber_info['ok'])}",
                f"mask=0x{int(prle_counter_ber_info['bit_mask']):04x}",
                f"phase=0x{int(prle_counter_ber_info['phase']):04x}",
                f"phase_support={prle_counter_ber_info['phase_support_count']}/"
                f"{prle_counter_ber_info['phase_probe_count']}",
                f"samples={prle_counter_ber_info['checked_samples']}",
                f"sample_errors={prle_counter_ber_info['sample_error_count']}",
                f"bit_errors={prle_counter_ber_info['bit_error_count']}/"
                f"{prle_counter_ber_info['total_bits']}",
                f"ber={prle_counter_ber_info['bit_error_rate']:.3e}",
                f"ber_ppm={prle_counter_ber_info['bit_error_rate_ppm']}",
            )
            if prle_counter_ber_info.get("errors"):
                print("prle-ber-first-errors:",
                      prle_counter_ber_info["errors"][:8])
            status["host_prle_counter_ber"] = prle_counter_ber_info
        if prle_gray_map_info is not None:
            expected_to_observed = ",".join(
                str(bit) if bit >= 0 else "-"
                for bit in prle_gray_map_info["expected_to_observed"])
            observed_to_expected = ",".join(
                str(bit) if bit >= 0 else "-"
                for bit in prle_gray_map_info["observed_to_expected"])
            print(
                "prle-gray-map:",
                f"ok={int(prle_gray_map_info['ok'])}",
                f"samples={prle_gray_map_info['sample_count']}",
                f"base={prle_gray_map_info['base']}",
                f"base_gray=0x{prle_gray_map_info['base_gray']:04x}",
                f"xor_mask=0x{prle_gray_map_info['xor_mask']:04x}",
                f"mapped={prle_gray_map_info['mapped_bit_count']}/16",
                f"exact={prle_gray_map_info['exact_match_count']}/"
                f"{prle_gray_map_info['sample_count']}",
                f"exact_x1000={prle_gray_map_info['exact_match_x1000']}",
                f"transition_conflicts={prle_gray_map_info['transition_conflict_count']}",
                f"non_onehot={prle_gray_map_info['transition_non_onehot_count']}",
                f"expected_to_observed={expected_to_observed}",
                f"observed_to_expected={observed_to_expected}",
            )
            status["host_prle_gray_map"] = prle_gray_map_info
    if int(status.get("psram_block_finalized_count") or 0) > 0:
        header_len = int(status.get("psram_block_header_bytes") or 64)
        header_len = min(max(header_len, struct.calcsize(LA_PRLE_BLOCK_HEADER_FMT)), 1024)
        header_raw = ctrl_la_prle_bench_read(dev, 0, header_len, args.timeout_ms)
        header = decode_la_prle_block_header(header_raw)
        print(
            "prle-block-header:",
            f"magic=0x{header['magic']:08x}",
            f"version={header['version']}",
            f"header={header['header_bytes']}",
            f"flags=0x{header['flags']:08x}",
            f"mode={header['mode']}",
            f"sequence={header['sequence']}",
            f"block={header['block_idx']}",
            f"block_bytes={header['block_bytes']}",
            f"payload={header['payload_bytes']}",
            f"frames={header['frame_count']}",
            f"sample_rate={header['sample_rate_hz']}",
            f"mask=0x{header['channel_mask']:04x}",
            f"observed={header['bytes_observed']}",
            f"encoded={header['raw_bytes_encoded']}",
        )
    result_class = la_prle_stream_result_class(status)
    product_summary = la_product_summary(
        "la-parlio-rle-psram-bench",
        "block-worker-prle-usb-stream",
        result_class,
        status,
        requested_target_bytes=target_bytes,
        target_bytes=int(status.get("target_bytes") or target_bytes),
        payload_bytes=direct_payload_bytes,
        psram_bytes=psram_bytes,
        sr_output=sr_output_path,
        prle_output=prle_output_path,
        trigger_info=status.get("host_trigger_info") or prle_trigger_info,
        readback_safe=True,
        validity="prle-stream",
        extra={
            "stream_ep_count": int(status.get("usb_stream_ep_count") or 0),
            "frame_count": int(status.get("frame_count") or 0),
            "rle_frame_count": int(status.get("rle_frame_count") or 0),
            "raw_frame_count": int(status.get("raw_frame_count") or 0),
            "compression_ratio_x1000": int(status.get("compression_ratio_x1000") or 0),
        },
    )
    status["product_summary"] = product_summary
    print(
        "prle-result:",
        f"class={result_class}",
        f"full_stop={status.get('psram_full_stop_requested')}",
        f"reason={status.get('psram_full_stop_reason')}"
        f"({LA_PRLE_FULL_STOP_REASONS.get(int(status.get('psram_full_stop_reason') or 0), 'unknown')})",
        f"seq={status.get('psram_full_stop_sequence_low')}",
        f"block={status.get('psram_full_stop_block_index')}",
        f"frames={status.get('frame_count')}",
        f"usb_completed={status.get('usb_stream_bytes_completed')}",
    )
    print_la_product_guidance(product_summary)
    if args.summary_json:
        write_capture_summary_json(args.summary_json, {
            "bench": {
                "synthetic_mode": synthetic_mode_name if not product_start else "",
            },
            "product_summary": product_summary,
            "status": status,
        })
    if stream_stats is not None and (
            int(stream_stats.get("missing_sequences") or 0) != 0 or
            int(stream_stats.get("sorted_sequence_errors") or 0) != 0 or
            int(stream_stats.get("duplicate_sequences") or 0) != 0 or
            int(stream_stats.get("bad_headers") or 0) != 0 or
            int(stream_stats.get("invalid_payload_lengths") or 0) != 0):
        raise SystemExit(2)
    if prle_decode_error is not None:
        print("prle-decode-error:", prle_decode_error)
        raise SystemExit(2)
    if result_class == LA_RESULT_CAPTURE_OVERFLOW:
        raise SystemExit(2)
    if prle_continuity_info is not None and not prle_continuity_info["ok"]:
        print("prle-continuity-errors:", prle_continuity_info["errors"])
        if prle_continuity_frame_errors:
            print("prle-continuity-frame-errors:",
                  prle_continuity_frame_errors[:8])
        raise SystemExit(2)
    if args.stream_usb:
        try:
            usb.util.release_interface(dev, INTERFACE_LA)
        except usb.core.USBError:
            pass
    return status


def la_prle_entropy_probe(args):
    active_channels = max(8, min(int(args.active_channels), 16))
    target_bytes = int(args.entropy_probe_bytes)
    if target_bytes <= 0:
        raise SystemExit("--entropy-probe-bytes must be positive")
    target_bytes &= ~127
    target_bytes = max(128, target_bytes)
    if target_bytes > 0x0FFFFFFF:
        raise SystemExit("--entropy-probe-bytes is too large for the current control encoding")
    psram_bytes = max(int(args.psram_buffer_bytes), la_product_storage_bytes(args))
    direct_payload_bytes = LA_PRLE_ZC_PAYLOAD_BYTES
    physical_channel_policy = prle_channel_policy_requested(args)
    if physical_channel_policy:
        channel_policy = prle_physical_channel_policy(args, active_channels)
        enabled_channel_mask = channel_policy["enabled_channel_mask"]
        raw_channel_mask = channel_policy["raw_channel_mask"]
        pair_raw_mask = 0
    else:
        enabled_channel_mask = prle_default_enabled_mask(active_channels)
        raw_channel_mask = 0
        pair_raw_mask = parse_prle_pair_policy(args, active_channels)

    dev = find_device(INTERFACE_LA, claim=False, configure=False)
    ctrl_la_raw_mem_set_clock(dev, args.rx_clock, args.rx_clk_gpio,
                              args.rx_sample_edge)
    if physical_channel_policy:
        ctrl_la_prle_bench_config(dev, 10, enabled_channel_mask)
        ctrl_la_prle_bench_config(dev, 11, raw_channel_mask)
    else:
        ctrl_la_prle_bench_config(dev, 1, active_channels)
    ctrl_la_prle_bench_config(dev, 2, psram_bytes)
    ctrl_la_prle_bench_config(dev, 3, target_bytes)
    ctrl_la_prle_bench_config(dev, 4, LA_PRLE_MODES["direct-internal-block"])
    ctrl_la_prle_bench_config(dev, 5, direct_payload_bytes)
    ctrl_la_prle_bench_config(dev, 7, 0)
    if not physical_channel_policy:
        ctrl_la_prle_bench_config(dev, 9, pair_raw_mask)
    ctrl_la_prle_bench_start(dev, args.sample_rate_hz, args.timeout_ms)
    status_map = ctrl_la_prle_channel_map(dev, args.timeout_ms)

    bytes_per_sec = max(1, la_estimated_raw_bytes_per_sec(args.sample_rate_hz))
    expected_seconds = target_bytes / bytes_per_sec
    deadline = time.monotonic() + max(expected_seconds + 2.0, 3.0)
    status = ctrl_la_prle_bench_status(dev, args.timeout_ms)
    status["host_prle_channel_map"] = status_map
    while not status.get("done") and time.monotonic() < deadline:
        time.sleep(0.01)
        status = ctrl_la_prle_bench_status(dev, args.timeout_ms)
    if not status.get("done") and status.get("active"):
        ctrl_la_prle_bench_stop(dev)
        time.sleep(0.05)
        status = ctrl_la_prle_bench_status(dev, args.timeout_ms)
    return status


def la_entropy_is_high(status, threshold_x1000):
    frames = int(status.get("frame_count") or 0)
    raw_frames = int(status.get("raw_frame_count") or 0)
    ratio = int(status.get("compression_ratio_x1000") or 0)
    overflow = any(int(status.get(name) or 0) for name in
                   ("raw_overflow", "encode_overflow",
                    "direct_overwrite_risk_count"))
    if overflow:
        return True, "probe-overflow"
    if frames == 0:
        return True, "no-probe-frames"
    if raw_frames > 0:
        return True, "mixed-raw-frame"
    if ratio <= int(threshold_x1000):
        return True, "low-rle-ratio"
    return False, "rle-useful"


def write_capture_summary_json(path, summary):
    if not path:
        return
    directory = os.path.dirname(path)
    if directory:
        os.makedirs(directory, exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        json.dump(summary, f, indent=2, sort_keys=True)
        f.write("\n")
    print(f"capture-summary-json: {path}")


def la_pack_bench(args):
    dev = find_device(INTERFACE_LA, claim=False, configure=False)
    pattern = LA_PACK_PATTERNS[args.pack_pattern]
    info = ctrl_la_pack_bench(dev, pattern, args.iterations)
    print("la-pack-bench:", info)
    if info["last_error"] == 0:
        print(
            f"pattern={args.pack_pattern} iterations={info['iterations']} raw_len={info['raw_len']} "
            f"match direct={info['direct_match']} lut={info['lut_match']} "
            f"selected_impl={info['selected_impl']} "
            f"ref={info['ref_avg_us']}/{info['ref_max_us']}us "
            f"direct={info['direct_avg_us']}/{info['direct_max_us']}us "
            f"lut={info['lut_avg_us']}/{info['lut_max_us']}us "
            f"speedup direct={info['direct_speedup_x1000'] / 1000:.2f}x "
            f"lut={info['lut_speedup_x1000'] / 1000:.2f}x"
    )


def la_rle_bench(args):
    dev = find_device(INTERFACE_LA, claim=False, configure=False)
    layout = LA_RLE_LAYOUTS[args.rle_layout]
    scenario = LA_RLE_SCENARIOS[args.rle_scenario]
    ctrl_la_rle_bench_config(dev, 1, args.sample_rate_hz)
    ctrl_la_rle_bench_config(dev, 2, args.spi_clock_hz)
    ctrl_la_rle_bench_config(dev, 3, args.active_channels)
    ctrl_la_rle_bench_config(dev, 4, args.iterations)
    ctrl_la_rle_bench_config(dev, 5, args.spi_burst_bytes)
    ctrl_la_rle_bench_config(dev, 6, args.spi_gap_bits)
    ctrl_la_rle_bench_config(dev, 7, args.psram_buffer_bytes)
    ctrl_la_rle_bench_config(dev, 8, LA_RLE_IMPLS[args.rle_impl])
    info = ctrl_la_rle_bench(dev, layout, scenario, max(args.timeout_ms, 10000))
    print("la-rle-bench:", info)
    if info["last_error"] != 0:
        return

    print(
        f"layout={args.rle_layout} scenario={args.rle_scenario} "
        f"impl={args.rle_impl} "
        f"sample_rate={hz3(info['sample_rate_hz'])} spi_clock={hz3(info['spi_clock_hz'])} "
        f"active_channels={info['active_channels']} lanes={info['spi_lane_count']} "
        f"burst={info['spi_burst_bytes']}B gap={info['spi_gap_bits']}bits"
    )
    print(
        f"block raw_len={info['raw_len']} sample_count={info['sample_count']} "
        f"interval={info['block_interval_us']}us block_rate={info['block_rate_x1000'] / 1000:.3f}/s "
        f"channel_raw_len={info['channel_raw_len']}"
    )
    print(
        f"input={rate3(info['bit_scrambler_input_bytes_per_sec'])} "
        f"active_raw_payload={rate3(info['active_raw_payload_bytes_per_sec'])} "
        f"encoded={rate3(info['encoded_bytes_per_sec'])}"
    )
    print(
        f"frame raw={info['raw_frame_len']}B rle={info['rle_frame_len']}B "
        f"payload raw={info['raw_payload_len']}B rle={info['rle_payload_len']}B "
        f"ratio={info['compression_ratio_x1000'] / 1000:.3f}x"
    )
    print(
        f"time rle={info['rle_avg_us']}/{info['rle_max_us']}us "
        f"psram_write={info['psram_write_avg_us']}/{info['psram_write_max_us']}us "
        f"total={info['total_avg_us']}/{info['total_max_us']}us "
        f"margin={info['realtime_margin_x1000'] / 1000:.3f}x pass={info['realtime_pass']}"
    )
    print(
        f"channels rle={info['useful_channel_count']} mask=0x{info['useful_channel_mask']:04x} "
        f"raw_fallback={info['raw_fallback_channel_count']} mask=0x{info['raw_fallback_channel_mask']:04x} "
        f"runs min/avg/max={info['min_channel_runs']}/"
        f"{(info['total_run_count'] / max(1, info['active_channels'])):.1f}/"
        f"{info['max_channel_runs']} "
        f"ch0(cs)={info['ch0_cs_runs']} ch1(sck)={info['ch1_sck_runs']} "
        f"ch2(mosi)={info['ch2_mosi_runs']} ch3(miso)={info['ch3_miso_runs']}"
    )
    print(
        f"codec impl={info['codec_impl']} entropy_units={info['entropy_sample_units']} "
        f"entropy_raw={info['entropy_raw_channel_count']} mask=0x{info['entropy_raw_channel_mask']:04x} "
        f"unit_rle={info['unit_rle_channel_count']} mask=0x{info['unit_rle_channel_mask']:04x} "
        f"unit_mixed={info['unit_rle_mixed_unit_count']} "
        f"unit_transitions={info['unit_rle_transition_count']} "
        f"estimated_runs min/max={info['entropy_estimated_runs_min']}/"
        f"{info['entropy_estimated_runs_max']}"
    )
    print(
        f"psram buffer={info['psram_buffer_bytes']}B written={info['psram_bytes_written']}B "
        f"wraps={info['psram_write_wraps']} checksum=0x{info['psram_checksum']:08x} "
        f"internal_alloc={info['internal_alloc_bytes']}B generation={info['generation_us']}us"
    )


def psram_bench(args):
    dev = find_device(INTERFACE_DAP, claim=False, configure=False)
    result = ctrl_psram_bench(dev, args.buffer_bytes, args.iterations,
                              args.dma_burst, args.verify,
                              args.chunk_bytes, args.dma_transfer_bytes,
                              args.alignment_bytes, args.outstanding,
                              args.page_cross)
    print("psram-bench:", result)
    print(
        "memory:",
        f"buffer_bytes={result.get('buffer_bytes')}",
        f"iterations={result.get('iterations')}",
        f"internal_chunk_bytes={result.get('internal_chunk_bytes')}",
        f"alloc_error=0x{result.get('alloc_error', 0):08x}",
        f"dma_error=0x{result.get('dma_error', 0):08x}",
        f"dma_chunk_bytes={result.get('dma_chunk_bytes')}",
        f"dma_psram_chunk_bytes={result.get('dma_psram_chunk_bytes')}",
        f"dma_burst_size={result.get('dma_burst_size')}",
        f"verify_error=0x{result.get('verify_error', 0):08x}",
        f"verify_checks={result.get('verify_checks')}",
        f"checksum=0x{result.get('checksum', 0):08x}",
    )
    print(
        "transfer-shape:",
        f"chunk={result.get('bench_chunk_bytes')}",
        f"dma_transfer={result.get('dma_transfer_bytes')}",
        f"alignment={result.get('alignment_bytes')}",
        f"page_cross={result.get('page_cross_requested')}",
        f"src_offset={result.get('src_offset_bytes')}",
        f"dst_offset={result.get('dst_offset_bytes')}",
        f"src_addr=0x{result.get('src_addr_low', 0):08x}",
        f"dst_addr=0x{result.get('dst_addr_low', 0):08x}",
        f"src_cross_2k={result.get('src_cross_2k_count')}",
        f"dst_cross_2k={result.get('dst_cross_2k_count')}",
        f"transfers={result.get('transfer_count')}",
        f"outstanding={result.get('dma_outstanding')}",
        f"async_error=0x{result.get('dma_async_error', 0):08x}",
        f"async_submit/complete={result.get('dma_async_submit_count')}/"
        f"{result.get('dma_async_complete_count')}",
        f"async_max_inflight={result.get('dma_async_max_inflight')}",
    )
    print(
        "axi-dma-regs:",
        f"misc=0x{result.get('axi_dma_misc_conf', 0):08x}",
        f"weight_en=0x{result.get('axi_dma_weight_en', 0):08x}",
        f"arb_timeout=0x{result.get('axi_dma_arb_timeout', 0):08x}",
        f"in_conf0={result.get('axi_dma_in_conf0_ch0', 0):08x}/"
        f"{result.get('axi_dma_in_conf0_ch1', 0):08x}/"
        f"{result.get('axi_dma_in_conf0_ch2', 0):08x}",
        f"out_conf0={result.get('axi_dma_out_conf0_ch0', 0):08x}/"
        f"{result.get('axi_dma_out_conf0_ch1', 0):08x}/"
        f"{result.get('axi_dma_out_conf0_ch2', 0):08x}",
        f"in_pri={result.get('axi_dma_in_pri_ch0', 0):08x}/"
        f"{result.get('axi_dma_in_pri_ch1', 0):08x}/"
        f"{result.get('axi_dma_in_pri_ch2', 0):08x}",
        f"out_pri={result.get('axi_dma_out_pri_ch0', 0):08x}/"
        f"{result.get('axi_dma_out_pri_ch1', 0):08x}/"
        f"{result.get('axi_dma_out_pri_ch2', 0):08x}",
        f"tcm_wrr=0x{result.get('hp_system_tcm_ram_wrr_config', 0):08x}",
    )
    print(
        "heap:",
        f"psram_free/largest_before={result.get('psram_free_before')}/"
        f"{result.get('psram_largest_before')}",
        f"psram_free/largest_after={result.get('psram_free_after')}/"
        f"{result.get('psram_largest_after')}",
        f"internal_free/largest_before={result.get('internal_free_before')}/"
        f"{result.get('internal_largest_before')}",
    )
    tests = (
        ("write32_cpu_store", "write32_bytes", "write32_us"),
        ("read32_cpu_checksum", "read32_bytes", "read32_us"),
        ("memset_psram", "memset_bytes", "memset_us"),
        ("memcpy_psram_to_internal", "memcpy_psram_to_internal_bytes", "memcpy_psram_to_internal_us"),
        ("memcpy_internal_to_psram", "memcpy_internal_to_psram_bytes", "memcpy_internal_to_psram_us"),
        ("memcpy_psram_to_psram", "memcpy_psram_to_psram_bytes", "memcpy_psram_to_psram_us"),
        ("memcpy_internal_to_internal", "memcpy_internal_to_internal_bytes", "memcpy_internal_to_internal_us"),
        ("dma_psram_to_internal", "dma_psram_to_internal_bytes", "dma_psram_to_internal_us"),
        ("dma_internal_to_psram", "dma_internal_to_psram_bytes", "dma_internal_to_psram_us"),
        ("dma_psram_to_psram", "dma_psram_to_psram_bytes", "dma_psram_to_psram_us"),
        ("dma_internal_to_internal", "dma_internal_to_internal_bytes", "dma_internal_to_internal_us"),
        ("dma_async_psram_to_psram", "dma_async_psram_to_psram_bytes", "dma_async_psram_to_psram_us"),
    )
    for name, bytes_key, us_key in tests:
        total = int(result.get(bytes_key) or 0)
        elapsed_us = int(result.get(us_key) or 0)
        if not total or not elapsed_us:
            print(f"{name}: unavailable")
            continue
        bps = (total * 1_000_000) // elapsed_us
        print(
            f"{name}: bytes={total} elapsed_us={elapsed_us} "
            f"rate={rate3(bps)}"
        )


def psram_dma_common_bench(args, engine):
    dev = find_device(INTERFACE_DAP, claim=False, configure=False)
    descriptor_bytes = 0 if args.ring_whole_buffer else (
        args.ring_descriptor_bytes or args.dma_transfer_bytes)
    mode = "p2p" if args.mode == "dedicated" else args.mode
    request = REQ_PSRAM_DMA2D_BENCH if engine == "dma2d" else REQ_PSRAM_DMA_RING_BENCH
    magic = PSRAM_DMA2D_BENCH_MAGIC if engine == "dma2d" else PSRAM_DMA_RING_BENCH_MAGIC
    result = ctrl_psram_dma_ring_bench(
        dev, args.buffer_bytes, args.iterations, args.verify, mode,
        descriptor_bytes, args.dma_burst, True, not args.link_in_internal,
        args.priority, args.weight, request=request, magic=magic)
    print(f"psram-{engine}-bench:", result)
    print(
        "config:",
        f"engine={engine}",
        f"direction={result.get('direction')}",
        f"buffer_bytes={result.get('buffer_bytes')}",
        f"descriptor_payload={result.get('descriptor_payload_bytes')}",
        f"data_burst={result.get('data_burst_bytes')}",
        f"descriptor_burst={result.get('descriptor_burst_enabled')}",
        f"link_items_in_psram={result.get('link_items_in_psram')}",
        f"priority={result.get('priority')}",
        f"weight={result.get('weight')}",
    )
    print(
        "status:",
        f"setup_error=0x{result.get('setup_error', 0):08x}",
        f"dma_error=0x{result.get('dma_error', 0):08x}",
        f"alloc_error=0x{result.get('alloc_error', 0):08x}",
        f"verify_error=0x{result.get('verify_error', 0):08x}",
        f"verify_checks={result.get('verify_checks')}",
        f"completed={result.get('completed')}",
        f"timeout={result.get('timeout')}",
    )
    print(
        "memory:",
        f"tx_nodes={result.get('tx_node_count')}",
        f"rx_nodes={result.get('rx_node_count')}",
        f"tx_align={result.get('tx_int_alignment')}/{result.get('tx_ext_alignment')}",
        f"rx_align={result.get('rx_int_alignment')}/{result.get('rx_ext_alignment')}",
        f"internal_chunk={result.get('internal_chunk_bytes')}",
        f"src=0x{result.get('src_addr_low', 0):08x}",
        f"dst=0x{result.get('dst_addr_low', 0):08x}",
    )
    print(
        "heap:",
        f"psram_free/largest_before={result.get('psram_free_before')}/"
        f"{result.get('psram_largest_before')}",
        f"psram_free/largest_after={result.get('psram_free_after')}/"
        f"{result.get('psram_largest_after')}",
        f"internal_free/largest_before={result.get('internal_free_before')}/"
        f"{result.get('internal_largest_before')}",
    )
    print(
        "axi-dma-regs:",
        f"misc=0x{result.get('axi_dma_misc_conf', 0):08x}",
        f"weight_en=0x{result.get('axi_dma_weight_en', 0):08x}",
        f"arb_timeout=0x{result.get('axi_dma_arb_timeout', 0):08x}",
        f"in_conf0=0x{result.get('axi_dma_in_conf0_ch0', 0):08x}",
        f"out_conf0=0x{result.get('axi_dma_out_conf0_ch0', 0):08x}",
        f"in_pri=0x{result.get('axi_dma_in_pri_ch0', 0):08x}",
        f"out_pri=0x{result.get('axi_dma_out_pri_ch0', 0):08x}",
        f"tcm_wrr=0x{result.get('hp_system_tcm_ram_wrr_config', 0):08x}",
    )
    for label, bytes_key in (
        ("copy_output_active", "bytes"),
        ("external_payload_active", "external_payload_bytes"),
    ):
        total = int(result.get(bytes_key) or 0)
        elapsed_us = int(result.get("active_us") or 0)
        if total and elapsed_us:
            bps = (total * 1_000_000) // elapsed_us
            print(f"{label}: bytes={total} active_us={elapsed_us} rate={rate3(bps)}")
    for label, us_key in (
        ("setup", "setup_us"),
        ("pre_sync", "pre_sync_us"),
        ("post_sync", "post_sync_us"),
        ("verify", "verify_us"),
    ):
        print(f"{label}: {result.get(us_key)} us")


def psram_dma_ring_bench(args):
    psram_dma_common_bench(args, "dma-ring")


def psram_dma2d_bench(args):
    psram_dma_common_bench(args, "dma2d")


def bps_from_result(result, bytes_key, us_key):
    total = int(result.get(bytes_key) or 0)
    elapsed_us = int(result.get(us_key) or 0)
    if not total or not elapsed_us:
        return 0
    return (total * 1_000_000) // elapsed_us


def psram_bench_matrix(args):
    dev = find_device(INTERFACE_DAP, claim=False, configure=False)
    chunks = [64, 256, 1024, 2048, 4096, 8192, 32768]
    alignments = [64, 256, 2048]
    dma_transfers = [2048, 4095, 8192]
    bursts = [16, 32, 64, 128]
    page_cross_values = [False, True]
    outstanding_values = args.outstanding_values or [args.outstanding]
    header = (
        "chunk,alignment,dma_transfer,burst,page_cross,outstanding,"
        "dma_psram_to_psram_Bps,dma_async_psram_to_psram_Bps,"
        "dma_psram_to_internal_Bps,dma_internal_to_psram_Bps,"
        "src_cross_2k,dst_cross_2k,transfers,async_submit,async_complete,"
        "async_max_inflight,dma_error,dma_async_error,"
        "axi_misc,axi_weight_en,axi_arb_timeout,axi_in_conf0,axi_out_conf0,tcm_wrr"
    )
    print(header)
    count = 0
    for chunk in chunks:
        for alignment in alignments:
            for dma_transfer in dma_transfers:
                for burst in bursts:
                    for outstanding in outstanding_values:
                        for page_cross in page_cross_values:
                            result = ctrl_psram_bench(
                                dev, args.buffer_bytes, args.iterations, burst, args.verify,
                                chunk, dma_transfer, alignment, outstanding, page_cross)
                            count += 1
                            print(
                                f"{result.get('bench_chunk_bytes')},"
                                f"{result.get('alignment_bytes')},"
                                f"{result.get('dma_transfer_bytes')},"
                                f"{result.get('dma_burst_size')},"
                                f"{result.get('page_cross_requested')},"
                                f"{result.get('dma_outstanding')},"
                                f"{bps_from_result(result, 'dma_psram_to_psram_bytes', 'dma_psram_to_psram_us')},"
                                f"{bps_from_result(result, 'dma_async_psram_to_psram_bytes', 'dma_async_psram_to_psram_us')},"
                                f"{bps_from_result(result, 'dma_psram_to_internal_bytes', 'dma_psram_to_internal_us')},"
                                f"{bps_from_result(result, 'dma_internal_to_psram_bytes', 'dma_internal_to_psram_us')},"
                                f"{result.get('src_cross_2k_count')},"
                                f"{result.get('dst_cross_2k_count')},"
                                f"{result.get('transfer_count')},"
                                f"{result.get('dma_async_submit_count')},"
                                f"{result.get('dma_async_complete_count')},"
                                f"{result.get('dma_async_max_inflight')},"
                                f"0x{result.get('dma_error', 0):08x},"
                                f"0x{result.get('dma_async_error', 0):08x},"
                                f"0x{result.get('axi_dma_misc_conf', 0):08x},"
                                f"0x{result.get('axi_dma_weight_en', 0):08x},"
                                f"0x{result.get('axi_dma_arb_timeout', 0):08x},"
                                f"0x{result.get('axi_dma_in_conf0_ch0', 0):08x}/"
                                f"{result.get('axi_dma_in_conf0_ch1', 0):08x}/"
                                f"{result.get('axi_dma_in_conf0_ch2', 0):08x},"
                                f"0x{result.get('axi_dma_out_conf0_ch0', 0):08x}/"
                                f"{result.get('axi_dma_out_conf0_ch1', 0):08x}/"
                                f"{result.get('axi_dma_out_conf0_ch2', 0):08x},"
                                f"0x{result.get('hp_system_tcm_ram_wrr_config', 0):08x}",
                                flush=True,
                            )
                            if args.limit and count >= args.limit:
                                return


def psram_reg_dump(args):
    dev = find_device(INTERFACE_DAP, claim=False, configure=False)
    info = ctrl_psram_reg_dump(dev)
    print("psram-reg-dump:", info)
    print(
        "sdk:",
        f"cpu={info['sdk_cpu_mhz']}MHz",
        f"spiram_enabled={info['sdk_spiram_enabled']}",
        f"spiram_hex={info['sdk_spiram_mode_hex']}",
        f"spiram_8line={info['sdk_spiram_use_8line']}",
        f"spiram_speed={info['sdk_spiram_speed_mhz']}MHz",
        f"flash={info['sdk_flash_freq_mhz']}MHz",
        f"flash_dio={info['sdk_flashmode_dio']}",
        f"flash_qio={info['sdk_flashmode_qio']}",
        f"l2={info['sdk_cache_l2_size']}B",
        f"line={info['sdk_cache_line_size']}B",
    )
    print(
        "runtime:",
        f"cpu={hz3(info['runtime_cpu_hz'])}",
        f"xtal={hz3(info['runtime_xtal_hz'])}",
        f"apb={hz3(info['runtime_apb_hz'])}",
        f"cpll={hz3(info['runtime_cpll_hz'])}",
        f"spll={hz3(info['runtime_spll_hz'])}",
        f"mpll={hz3(info['runtime_mpll_hz'])}",
    )
    print(
        "psram:",
        f"src_sel={info['psram_clk_src_sel']}",
        f"src={hz3(info['psram_src_hz'])}",
        f"core_div={info['psram_core_div']}",
        f"core={hz3(info['psram_core_hz'])}",
        f"mspi2_bus_div={info['mspi2_bus_div']}",
        f"mspi2_bus={hz3(info['mspi2_bus_hz'])}",
        f"mspi3_bus_div={info['mspi3_bus_div']}",
        f"mspi3_bus={hz3(info['mspi3_bus_hz'])}",
    )
    print(
        "psram-mode:",
        f"axi={info['psram_axi_req_en']}",
        f"rd_splice={info['psram_ar_splice_en']}",
        f"wr_splice={info['psram_aw_splice_en']}",
        f"ddr={info['psram_ddr_en']}",
        f"oct_cmd_addr={info['psram_oct_cmd_addr_en']}",
        f"hex_data={info['psram_hex_data_en']}",
        f"addr_bits={info['psram_addr_bits']}",
        f"rd_dummy={info['psram_rd_dummy_cycles']}",
        f"wr_dummy={info['psram_wr_dummy_cycles']}",
        f"rd_cmd_bits={info['psram_rd_cmd_bits']}",
        f"wr_cmd_bits={info['psram_wr_cmd_bits']}",
        f"rd_cmd=0x{info['psram_rd_cmd_value']:04x}",
        f"wr_cmd=0x{info['psram_wr_cmd_value']:04x}",
        f"err_int=0x{info['psram_error_int_bits']:08x}",
    )
    print(
        "flash:",
        f"src_sel={info['flash_clk_src_sel']}",
        f"src={hz3(info['flash_src_hz'])}",
        f"core_div={info['flash_core_div']}",
        f"core={hz3(info['flash_core_hz'])}",
        f"bus_div={info['flash_bus_div']}",
        f"bus={hz3(info['flash_bus_hz'])}",
        f"mode_bits=0x{info['flash_mode_bits']:08x}",
    )
    print(
        "raw-regs:",
        f"hp_peri=0x{info['hp_peri_clk_ctrl00']:08x}",
        f"mspi2_clk=0x{info['mspi2_sram_clk_reg']:08x}",
        f"mspi3_clk=0x{info['mspi3_clock_reg']:08x}",
        f"cache_sctrl=0x{info['mspi2_cache_sctrl']:08x}",
        f"sram_cmd=0x{info['mspi2_sram_cmd']:08x}",
        f"smem_ddr=0x{info['mspi2_smem_ddr']:08x}",
        f"flash_clock=0x{info['flash_clock_reg']:08x}",
        f"flash_ctrl=0x{info['flash_ctrl_reg']:08x}",
    )


def la_bench_rx(args):
    if args.mode not in ("count", "memcpy"):
        raise SystemExit("la-bench-rx requires --mode count or --mode memcpy")
    dev = find_device(INTERFACE_LA, claim=False, configure=False)
    ctrl_la_bench_rx_start(dev, args.mode, args.sample_rate_hz)
    if not args.quiet:
        print("la-bench-rx-start:", ctrl_la_status(dev))
    time.sleep(args.seconds)
    ctrl_la_bench_rx_stop(dev)
    status = ctrl_la_status(dev)
    print("la-bench-rx-stop:", status)
    print(
        f"mode={args.mode} sample_rate={args.sample_rate_hz} seconds={args.seconds:.3f} "
        f"callbacks={status.get('partial_callback_count')} "
        f"cb_per_sec={status.get('partial_callbacks_per_sec')} "
        f"partial_bytes={status.get('partial_bytes_total')} "
        f"partial_Bps={status.get('partial_bytes_per_sec')} "
        f"block_min/avg/max={status.get('partial_min_bytes')}/"
        f"{status.get('partial_avg_bytes')}/{status.get('partial_max_bytes')} "
        f"memcpy_bytes={status.get('isr_memcpy_bytes_total')} "
        f"memcpy_Bps={status.get('isr_memcpy_bytes_per_sec')} "
        f"raw_hw={status.get('raw_ring_high_watermark')} "
        f"bench_raw_overflow={status.get('benchmark_raw_overflow')} "
        f"rx_overflow={status.get('rx_overflow')} "
        f"callback_avg/max_us={status.get('callback_avg_us')}/"
        f"{status.get('callback_max_us')}"
    )


def la_rx_start(args):
    dev = find_device(INTERFACE_LA, claim=False, configure=False)
    ctrl_la_bench_rx_start(dev, "count", args.sample_rate_hz)
    status = ctrl_la_status(dev)
    print("la-rx-start:", status)
    print(
        f"PARLIO RX count-only started: sample_rate={args.sample_rate_hz} "
        f"rx_clk_gpio=23 stop_with='la-stop' or 'la-bench-rx --mode count --seconds 0'"
    )


def la_pattern_clock_start(args):
    dev = find_device(INTERFACE_LA, claim=False, configure=False)
    ctrl_la_pattern_clock_start(dev, args.base_hz)
    print(
        "pattern clocks started: "
        "GPIO26=20MHz GPIO27=10MHz GPIO28=5MHz GPIO29=2.5MHz"
    )


def la_pattern_clock_stop(args):
    dev = find_device(INTERFACE_LA, claim=False, configure=False)
    ctrl_la_pattern_clock_stop(dev)
    print("pattern clocks stopped")


def la_hw_pattern_start(args):
    kind = LA_HW_PATTERN_KINDS[args.hw_kind]
    dev = find_device(INTERFACE_LA, claim=False, configure=False)
    ctrl_la_hw_pattern_config(dev, 1, kind)
    if args.hw_kind == "uart":
        ctrl_la_hw_pattern_config(dev, 3, args.uart_baud)
    elif args.hw_kind == "i2c":
        ctrl_la_hw_pattern_config(dev, 2, args.i2c_clock_hz)
    else:
        pattern_hz = args.base_hz if args.hw_kind in (
        "pwm", "counter", "counter12", "walking16", "counter16", "gray16",
        "counter15clk", "gray15clk", "counter14clk", "gray14clk",
        "density-lowclk", "density-mixedclk", "density-highclk",
        "counter8clk"
        ) else args.spi_clock_hz
        ctrl_la_hw_pattern_config(dev, 2, pattern_hz)
    ctrl_la_hw_pattern_start(dev, kind)
    info = ctrl_la_hw_pattern_info(dev, args.timeout_ms)
    print("la-hw-pattern-start:", info)
    if args.hw_kind == "spi":
        print(
            "pins: GPIO26=CS GPIO27=SCK GPIO28=MOSI GPIO29=LOW; "
            "connect to GPIO39..42 for LA0..LA3"
        )
    elif args.hw_kind == "uart":
        print(
            "pins: GPIO26=UART_TX GPIO27..29=LOW; "
            "connect GPIO26 to GPIO39 for LA0"
        )
    elif args.hw_kind == "counter":
        print(
            "pins: GPIO26..29=PARLIO_TX 4-bit counter D0..D3; "
            "connect GPIO26..29 to GPIO39..42 for LA0..LA3"
        )
    elif args.hw_kind == "counter8clk":
        print(
            "pins: GPIO20,GPIO21,GPIO22,GPIO2,GPIO3,GPIO4,GPIO5,GPIO6="
            "PARLIO_TX 8-bit counter D0..D7; GPIO23=TX clk out. "
            "Recommended J1 loopback: GPIO23->GPIO36, GPIO20->GPIO46, "
            "GPIO21->GPIO47, GPIO22->GPIO53, GPIO2->GPIO54, GPIO3->GPIO37, "
            "GPIO4->GPIO24, GPIO5->GPIO25, GPIO6->GPIO7."
        )
    elif args.hw_kind == "counter12":
        print(
            "pins: GPIO26..33,GPIO20,GPIO21,GPIO22,GPIO6,GPIO13,GPIO14,GPIO15,GPIO12="
            "PARLIO_TX 16-bit bus; connect GPIO26..33 to GPIO39..46, "
            "GPIO20/21/22/6 to GPIO47..50, GPIO13/14/15 to GPIO52..54, "
            "and GPIO12 to GPIO11 for LA0..LA15"
        )
    elif args.hw_kind == "walking16":
        print(
            "pins: GPIO26..33,GPIO20,GPIO21,GPIO22,GPIO6,GPIO13,GPIO14,GPIO15,GPIO12="
            "PARLIO_TX walking-one-hot D0..D15; connect GPIO26..33 to GPIO39..46, "
            "GPIO20/21/22/6 to GPIO47..50, GPIO13/14/15 to GPIO52..54, "
            "and GPIO12 to GPIO11 for LA0..LA15"
        )
    elif args.hw_kind in ("counter16", "gray16"):
        print(
            f"pins: GPIO26..33,GPIO20,GPIO21,GPIO22,GPIO6,GPIO13,GPIO14,GPIO15,GPIO12="
            f"PARLIO_TX {args.hw_kind} D0..D15; GPIO17=TX clk out. "
            "Connect data pins to LA0..LA15 and GPIO17 to GPIO16 for external RX clock."
        )
    elif args.hw_kind in ("counter15clk", "gray15clk", "counter14clk", "gray14clk",
                          "density-lowclk", "density-mixedclk", "density-highclk"):
        data_bits = 14 if "14" in args.hw_kind else 15
        print(
            f"pins: GPIO26..33,GPIO20,GPIO21,GPIO22,GPIO6,GPIO13,GPIO14,GPIO15="
            f"PARLIO_TX {args.hw_kind} D0..D{data_bits - 1}; GPIO12/D15 is not driven. "
            "GPIO17=TX clk out; connect GPIO17 to GPIO16 and LA15/GPIO11 as the sample clock."
        )
    elif args.hw_kind == "i2c":
        print(
            "pins: GPIO26=SCL GPIO27=SDA GPIO28..29=LOW; "
            "connect GPIO26..27 to GPIO39..40 for LA0..LA1"
        )
    else:
        print("pins: GPIO26=20MHz GPIO27=10MHz GPIO28=5MHz GPIO29=2.5MHz")


def la_hw_pattern_stop(args):
    dev = find_device(INTERFACE_LA, claim=False, configure=False)
    ctrl_la_hw_pattern_stop(dev)
    print("la-hw-pattern-stop:", ctrl_la_hw_pattern_info(dev, args.timeout_ms))


def la_hw_pattern_info(args):
    dev = find_device(INTERFACE_LA, claim=False, configure=False)
    print("la-hw-pattern-info:", ctrl_la_hw_pattern_info(dev, args.timeout_ms))


def la_raw_to_sr(args):
    if not args.input:
        raise SystemExit("la-raw-to-sr requires --input")
    if not args.sr_output:
        raise SystemExit("la-raw-to-sr requires --sr-output")
    data_width, layout, _ = raw_mem_format_from_args(args, 16, "16x4")
    if data_width != 16 or layout != LA_RLE_LAYOUTS["16x4"]:
        raise SystemExit("la-raw-to-sr currently supports raw layout 16x4 only")
    rc = raw_16x4_file_to_sr(args.input, args.sr_output,
                             args.sample_rate_hz, args.sigrok_decode)
    if rc:
        raise SystemExit(rc)


def decode_group_major_channels(raw, channel_count=4):
    sample_count = (len(raw) // 8) * 4
    channels = [[0] * sample_count for _ in range(channel_count)]
    sample_index = 0
    for off in range(0, sample_count * 2, 8):
        group = raw[off:off + 8]
        for sample in range(4):
            if channel_count > 0:
                channels[0][sample_index + sample] = (group[0] >> sample) & 1
            if channel_count > 1:
                channels[1][sample_index + sample] = (group[0] >> (4 + sample)) & 1
            if channel_count > 2:
                channels[2][sample_index + sample] = (group[1] >> sample) & 1
            if channel_count > 3:
                channels[3][sample_index + sample] = (group[1] >> (4 + sample)) & 1
        sample_index += 4
    return channels


def decode_16x4_group_major_to_sigrok_logic(raw):
    raw = raw[:len(raw) & ~7]
    sample_count = (len(raw) // 8) * 4
    logic = bytearray(sample_count * 2)
    out = 0
    for off in range(0, len(raw), 8):
        group = raw[off:off + 8]
        for sample in range(4):
            word = 0
            for pair, value in enumerate(group):
                if value & (1 << sample):
                    word |= 1 << (pair * 2)
                if value & (1 << (4 + sample)):
                    word |= 1 << (pair * 2 + 1)
            logic[out] = word & 0xFF
            logic[out + 1] = (word >> 8) & 0xFF
            out += 2
    return bytes(logic)


def iter_16x4_group_major_words(raw):
    raw = raw[:len(raw) & ~7]
    for off in range(0, len(raw), 8):
        group = raw[off:off + 8]
        for sample in range(4):
            word = 0
            for pair, value in enumerate(group):
                if value & (1 << sample):
                    word |= 1 << (pair * 2)
                if value & (1 << (4 + sample)):
                    word |= 1 << (pair * 2 + 1)
            yield word


def words_to_sigrok_logic(words):
    logic = bytearray(len(words) * 2)
    out = 0
    for word in words:
        word &= 0xFFFF
        logic[out] = word & 0xFF
        logic[out + 1] = (word >> 8) & 0xFF
        out += 2
    return bytes(logic)


def iter_sigrok_logic_words(logic):
    logic = logic[:len(logic) & ~1]
    for off in range(0, len(logic), 2):
        yield logic[off] | (logic[off + 1] << 8)


def pack_16x4_words_to_group_major(words):
    out = bytearray(((len(words) + 3) // 4) * 8)
    for sample_index, word in enumerate(words):
        phase = sample_index & 3
        group_offset = (sample_index >> 2) * 8
        word &= 0xFFFF
        for pair in range(8):
            if word & (1 << (pair * 2)):
                out[group_offset + pair] |= 1 << phase
            if word & (1 << (pair * 2 + 1)):
                out[group_offset + pair] |= 1 << (phase + 4)
    return bytes(out)


def iter_trigger_edge_samples(words, channel, edge):
    if channel < 0 or channel >= 16:
        raise ValueError("--trigger-channel must be 0..15")
    if edge not in ("rising", "falling", "either"):
        raise ValueError("--edge must be rising, falling, or either")
    prev = None
    mask = 1 << channel
    for sample_index, word in enumerate(words):
        level = 1 if (word & mask) else 0
        if prev is not None and level != prev:
            if edge == "either":
                yield sample_index
            elif edge == "rising" and prev == 0 and level == 1:
                yield sample_index
            elif edge == "falling" and prev == 1 and level == 0:
                yield sample_index
        prev = level


def find_trigger_edge_sample(words, channel, edge):
    return next(iter_trigger_edge_samples(words, channel, edge), None)


def trigger_window_requested(args):
    return getattr(args, "trigger", "none") in ("gpio", "pc") and bool(
        getattr(args, "trigger_sample_search", True))


def select_trigger_edge_sample(words, channel, edge, firmware_snapshot_sample,
                               pre_samples, search_margin_samples):
    search_start_sample = 0
    if firmware_snapshot_sample > 0:
        search_start_sample = max(
            0,
            int(firmware_snapshot_sample) -
            max(0, int(pre_samples)) -
            max(0, int(search_margin_samples)),
        )

    first_edge_sample = None
    selected_sample = None
    selected_by = "not-found"
    closest_sample = None
    closest_distance = None
    edge_count_scanned = 0

    for sample_index in iter_trigger_edge_samples(words, channel, edge):
        edge_count_scanned += 1
        if first_edge_sample is None:
            first_edge_sample = sample_index
        if firmware_snapshot_sample > 0:
            distance = abs(sample_index - int(firmware_snapshot_sample))
            if closest_distance is None or distance < closest_distance:
                closest_distance = distance
                closest_sample = sample_index
            if sample_index >= search_start_sample:
                selected_sample = sample_index
                selected_by = "snapshot-window-first"
                break
        else:
            selected_sample = sample_index
            selected_by = "first"
            break

    if selected_sample is None and firmware_snapshot_sample > 0 and closest_sample is not None:
        selected_sample = closest_sample
        selected_by = "snapshot-closest-fallback"
    elif selected_sample is None and first_edge_sample is not None:
        selected_sample = first_edge_sample
        selected_by = "first-fallback"

    return selected_sample, {
        "first_edge_sample": first_edge_sample,
        "closest_edge_sample": closest_sample,
        "closest_edge_delta_samples": (
            None if closest_distance is None else int(closest_distance)
        ),
        "edge_count_scanned": int(edge_count_scanned),
        "search_start_sample": int(search_start_sample),
        "selected_by": selected_by,
    }


def write_trigger_window_outputs_from_words(words, status, args, base_path,
                                            source_format,
                                            sample_offset=0):
    if not trigger_window_requested(args):
        return None
    words = list(words)
    if not words:
        return {
            "ok": False,
            "reason": "no-samples-for-trigger-search",
        }

    if getattr(args, "trigger", "none") == "gpio":
        firmware_snapshot_sample = int(status.get("gpio_trigger_bytes_snapshot") or 0) // 2
    else:
        firmware_snapshot_sample = 0
    trigger_sample, selection = select_trigger_edge_sample(
        words,
        args.trigger_channel,
        args.edge,
        firmware_snapshot_sample,
        args.pre_samples,
        args.trigger_search_margin_samples,
    )
    if trigger_sample is None:
        info = {
            "ok": False,
            "reason": "trigger-edge-not-found",
            "sample_count": len(words),
            "sample_offset": int(sample_offset),
            "trigger_channel": args.trigger_channel,
            "edge": args.edge,
            "trigger_mode": args.trigger,
            "source_format": source_format,
            **selection,
        }
        print("trigger-window:", info)
        return info

    pre_samples = max(0, int(args.pre_samples))
    post_samples = max(0, int(args.post_samples))
    start_sample = max(0, trigger_sample - pre_samples)
    end_sample = min(len(words), trigger_sample + post_samples)
    if end_sample <= start_sample:
        end_sample = min(len(words), trigger_sample + 1)
    window_words = words[start_sample:end_sample]

    stem = os.path.splitext(base_path)[0] if base_path else (
        f"capture/hb_trigger_ch{args.trigger_channel}_"
        f"{int(args.sample_rate_hz) // 1000}k_{time.strftime('%Y%m%d_%H%M%S')}"
    )
    trigger_raw_path = waveform_output_path(stem + "_trigger.raw")
    trigger_sr_path = waveform_output_path(stem + "_trigger.sr")
    trigger_json_path = waveform_output_path(stem + "_trigger.json")
    trigger_raw = pack_16x4_words_to_group_major(window_words)
    trigger_logic = words_to_sigrok_logic(window_words)
    ensure_output_parent_dir(trigger_raw_path)
    with open(trigger_raw_path, "wb") as f:
        f.write(trigger_raw)
    trigger_sr_path = write_sigrok_sr(trigger_sr_path, trigger_logic,
                                      args.sample_rate_hz, 16)
    trigger_dsl_path = os.path.splitext(trigger_sr_path)[0] + ".dsl"
    info = {
        "ok": True,
        "trigger_mode": args.trigger,
        "source_format": source_format,
        "trigger_channel": int(args.trigger_channel),
        "edge": args.edge,
        "trigger_sample_index": int(sample_offset + trigger_sample),
        "trigger_sample_index_in_readback": int(trigger_sample),
        "window_start_sample": int(sample_offset + start_sample),
        "window_end_sample": int(sample_offset + end_sample),
        "window_start_sample_in_readback": int(start_sample),
        "window_end_sample_in_readback": int(end_sample),
        "window_sample_count": len(window_words),
        "trigger_sample_in_window": int(trigger_sample - start_sample),
        "pre_requested": pre_samples,
        "post_requested": post_samples,
        "pre_available": int(trigger_sample - start_sample),
        "post_available": int(end_sample - trigger_sample),
        "firmware_bytes_snapshot": int(status.get("gpio_trigger_bytes_snapshot") or 0),
        "firmware_snapshot_sample_estimate": firmware_snapshot_sample,
        "firmware_snapshot_delta_samples": int(
            trigger_sample - firmware_snapshot_sample
        ) if firmware_snapshot_sample else None,
        "trigger_search_margin_samples": int(args.trigger_search_margin_samples),
        "pc_side_search": True,
        **selection,
        "raw_output": trigger_raw_path,
        "sr_output": trigger_sr_path,
        "dsl_output": trigger_dsl_path if os.path.exists(trigger_dsl_path) else "",
        "raw_bytes": len(trigger_raw),
    }
    write_capture_summary_json(trigger_json_path, info)
    print(
        "trigger-window:",
        f"channel={info['trigger_channel']}",
        f"edge={info['edge']}",
        f"sample={info['trigger_sample_index']}",
        f"window={info['window_start_sample']}..{info['window_end_sample']}",
        f"trigger_in_window={info['trigger_sample_in_window']}",
        f"pre={info['pre_available']}/{info['pre_requested']}",
        f"post={info['post_available']}/{info['post_requested']}",
        f"firmware_snapshot_sample={info['firmware_snapshot_sample_estimate']}",
        f"delta_samples={info['firmware_snapshot_delta_samples']}",
        f"selected_by={info['selected_by']}",
        f"search_start={info['search_start_sample']}",
        f"first_edge={info['first_edge_sample']}",
        f"source={source_format}",
        f"raw={trigger_raw_path}",
        f"sr={trigger_sr_path}",
        f"dsl={info['dsl_output']}",
    )
    return info


def write_trigger_window_outputs(raw, status, args, base_raw_path,
                                 sample_offset=0):
    if not trigger_window_requested(args):
        return None
    if not raw:
        return {
            "ok": False,
            "reason": "no-raw-readback",
        }
    if args.raw_layout is not None and args.raw_layout != "16x4":
        return {
            "ok": False,
            "reason": "trigger-search-supports-16x4-only",
        }
    return write_trigger_window_outputs_from_words(
        iter_16x4_group_major_words(raw),
        status,
        args,
        base_raw_path,
        "raw-16x4-group-major",
        sample_offset=sample_offset,
    )


def gray16_to_binary(value):
    value &= 0xFFFF
    value ^= value >> 8
    value ^= value >> 4
    value ^= value >> 2
    value ^= value >> 1
    return value & 0xFFFF


def binary_to_gray16(value):
    value &= 0xFFFF
    return (value ^ (value >> 1)) & 0xFFFF


def onehot_bit_index(value):
    value &= 0xFFFF
    if value == 0 or (value & (value - 1)) != 0:
        return -1
    return value.bit_length() - 1


def remap_observed_to_expected(word, observed_to_expected):
    remapped = 0
    for observed_bit, expected_bit in enumerate(observed_to_expected):
        if expected_bit >= 0 and (word & (1 << observed_bit)):
            remapped |= 1 << expected_bit
    return remapped & 0xFFFF


def infer_gray16_bit_map(words, discard_samples=0, max_samples=65536):
    window = []
    for sample_index, word in enumerate(words):
        if sample_index < discard_samples:
            continue
        window.append(word & 0xFFFF)
        if len(window) >= max_samples:
            break
    if len(window) < 2:
        return {
            "ok": False,
            "discard_samples": int(discard_samples),
            "sample_count": len(window),
            "base": 0,
            "base_gray": 0,
            "xor_mask": 0,
            "mapped_bit_count": 0,
            "transition_conflict_count": 0,
            "transition_non_onehot_count": 0,
            "exact_match_count": 0,
            "exact_match_x1000": 0,
            "expected_to_observed": [-1] * 16,
            "observed_to_expected": [-1] * 16,
        }

    observed_transition_bits = []
    for idx in range(len(window) - 1):
        observed_transition_bits.append(
            onehot_bit_index((window[idx] ^ window[idx + 1]) & 0xFFFF))

    # Brute-force the Gray phase using only the first short window, then apply
    # that phase to the full requested sample window to discover high bits.
    phase_probe_count = min(len(observed_transition_bits), 512)
    best_score = None
    candidate_bases = []
    for base in range(65536):
        expected_to_observed = [-1] * 16
        conflicts = 0
        non_onehot = 0
        consistent = 0
        for idx in range(phase_probe_count):
            observed_bit = observed_transition_bits[idx]
            if observed_bit < 0:
                non_onehot += 1
                continue
            expected_diff = (
                binary_to_gray16(base + idx) ^
                binary_to_gray16(base + idx + 1)
            ) & 0xFFFF
            expected_bit = onehot_bit_index(expected_diff)
            if expected_bit < 0:
                conflicts += 1
                continue
            previous = expected_to_observed[expected_bit]
            if previous < 0:
                expected_to_observed[expected_bit] = observed_bit
                consistent += 1
            elif previous == observed_bit:
                consistent += 1
            else:
                conflicts += 1
        mapped = sum(1 for bit in expected_to_observed if bit >= 0)
        score = (conflicts, non_onehot, -consistent, -mapped)
        if best_score is None or score < best_score:
            best_score = score
            candidate_bases = [base]
        elif score == best_score:
            candidate_bases.append(base)

    def map_score_for_base(candidate_base, transition_bits):
        candidate_map = [-1] * 16
        conflicts = 0
        non_onehot = 0
        consistent = 0
        for idx, observed_bit in enumerate(transition_bits):
            if observed_bit < 0:
                non_onehot += 1
                continue
            expected_diff = (
                binary_to_gray16(candidate_base + idx) ^
                binary_to_gray16(candidate_base + idx + 1)
            ) & 0xFFFF
            expected_bit = onehot_bit_index(expected_diff)
            if expected_bit < 0:
                conflicts += 1
                continue
            previous = candidate_map[expected_bit]
            if previous < 0:
                candidate_map[expected_bit] = observed_bit
                consistent += 1
            elif previous == observed_bit:
                consistent += 1
            else:
                conflicts += 1
        mapped = sum(1 for bit in candidate_map if bit >= 0)
        return (conflicts, non_onehot, -consistent, -mapped), candidate_map

    full_best = None
    for candidate_base in candidate_bases:
        full_score, _ = map_score_for_base(candidate_base, observed_transition_bits)
        if full_best is None or full_score < full_best[0]:
            full_best = (full_score, candidate_base)

    base = full_best[1] if full_best else (candidate_bases[0] if candidate_bases else 0)
    expected_to_observed = [-1] * 16
    transition_conflicts = 0
    transition_non_onehot = 0
    for idx, observed_bit in enumerate(observed_transition_bits):
        if observed_bit < 0:
            transition_non_onehot += 1
            continue
        expected_diff = (
            binary_to_gray16(base + idx) ^
            binary_to_gray16(base + idx + 1)
        ) & 0xFFFF
        expected_bit = onehot_bit_index(expected_diff)
        if expected_bit < 0:
            transition_conflicts += 1
            continue
        previous = expected_to_observed[expected_bit]
        if previous < 0:
            expected_to_observed[expected_bit] = observed_bit
        elif previous != observed_bit:
            transition_conflicts += 1

    observed_to_expected = [-1] * 16
    inverse_conflicts = 0
    for expected_bit, observed_bit in enumerate(expected_to_observed):
        if observed_bit < 0:
            continue
        previous = observed_to_expected[observed_bit]
        if previous < 0:
            observed_to_expected[observed_bit] = expected_bit
        elif previous != expected_bit:
            inverse_conflicts += 1

    mapped_mask = 0
    for expected_bit, observed_bit in enumerate(expected_to_observed):
        if observed_bit >= 0:
            mapped_mask |= 1 << expected_bit
    first_remapped = remap_observed_to_expected(window[0], observed_to_expected)
    base_gray = binary_to_gray16(base)
    xor_mask = (first_remapped ^ base_gray) & mapped_mask

    exact_match_count = 0
    for idx, word in enumerate(window):
        expected = binary_to_gray16(base + idx)
        remapped = remap_observed_to_expected(word, observed_to_expected)
        if ((remapped ^ xor_mask) & mapped_mask) == (expected & mapped_mask):
            exact_match_count += 1

    mapped_bit_count = sum(1 for bit in expected_to_observed if bit >= 0)
    exact_match_x1000 = int((exact_match_count * 1000) / max(1, len(window)))
    return {
        "ok": (mapped_bit_count == 16 and inverse_conflicts == 0 and
               transition_conflicts == 0 and transition_non_onehot == 0 and
               exact_match_count == len(window)),
        "discard_samples": int(discard_samples),
        "sample_count": len(window),
        "phase_probe_count": phase_probe_count,
        "base": base & 0xFFFF,
        "base_gray": base_gray,
        "xor_mask": xor_mask,
        "mapped_mask": mapped_mask,
        "mapped_bit_count": mapped_bit_count,
        "transition_conflict_count": transition_conflicts + inverse_conflicts,
        "transition_non_onehot_count": transition_non_onehot,
        "exact_match_count": exact_match_count,
        "exact_match_x1000": exact_match_x1000,
        "expected_to_observed": expected_to_observed,
        "observed_to_expected": observed_to_expected,
    }


def required_counter_transition_mask(checked_samples):
    required = 0
    for bit in range(16):
        if checked_samples >= (1 << bit):
            required |= 1 << bit
    return required


def low_contiguous_mask_width(bit_mask):
    bit_mask &= 0xFFFF
    if bit_mask == 0:
        return 0
    if bit_mask & (bit_mask + 1):
        return None
    return bit_mask.bit_count()


def counter_required_transition_mask(checked_samples, bit_mask=0xFFFF):
    return required_counter_transition_mask(checked_samples) & (bit_mask & 0xFFFF)


def validate_counter_words(words, kind, discard_samples=16, max_reported_errors=16,
                           bit_mask=0xFFFF, max_repeat=1):
    if kind not in ("counter16", "gray16"):
        raise ValueError(f"unsupported counter validation kind: {kind}")
    bit_mask &= 0xFFFF
    if bit_mask == 0:
        bit_mask = 0xFFFF
    low_width = low_contiguous_mask_width(bit_mask)
    low_contiguous = low_width is not None
    if kind == "gray16" and bit_mask != 0xFFFF:
        raise ValueError("masked gray16 continuity validation is not supported")
    prev_word = None
    prev_binary = None
    total_samples = 0
    checked = 0
    bad_count = 0
    duplicate_count = 0
    jump_count = 0
    gray_hamming_bad_count = 0
    transition_mask = 0
    errors = []
    preview = []
    repeat_count = 1
    max_repeat = max(1, int(max_repeat))

    for word in words:
        word &= bit_mask
        if len(preview) < 16:
            preview.append(word)
        binary = gray16_to_binary(word) if kind == "gray16" else word
        if total_samples < discard_samples:
            total_samples += 1
            prev_word = None
            prev_binary = None
            continue
        if prev_binary is not None:
            step_mask = bit_mask if low_contiguous else 0xFFFF
            step = (binary - prev_binary) & step_mask
            gray_hamming = (word ^ prev_word).bit_count()
            transition_mask |= (word ^ prev_word) & bit_mask
            checked += 1
            bad = False
            if low_contiguous:
                if step == 0:
                    duplicate_count += 1
                    repeat_count += 1
                    bad = repeat_count > max_repeat
                elif step == 1:
                    repeat_count = 1
                else:
                    jump_count += 1
                    repeat_count = 1
                    bad = True
            if kind == "gray16" and gray_hamming != 1:
                gray_hamming_bad_count += 1
                bad = True
            if bad:
                bad_count += 1
                if len(errors) < max_reported_errors:
                    errors.append({
                        "sample_index": total_samples,
                        "prev_word": prev_word,
                        "word": word,
                        "prev_binary": prev_binary,
                        "binary": binary,
                        "step": step,
                        "gray_hamming": gray_hamming,
                        "repeat_count": repeat_count,
                    })
        prev_word = word
        prev_binary = binary
        total_samples += 1

    required_mask = counter_required_transition_mask(checked, bit_mask)
    missing_required_mask = required_mask & ~transition_mask
    return {
        "kind": kind,
        "bit_mask": bit_mask,
        "low_contiguous": bool(low_contiguous),
        "low_contiguous_width": int(low_width or 0),
        "max_repeat": max_repeat,
        "discard_samples": int(discard_samples),
        "total_samples": total_samples,
        "checked_samples": checked,
        "bad_count": bad_count,
        "duplicate_count": duplicate_count,
        "jump_count": jump_count,
        "gray_hamming_bad_count": gray_hamming_bad_count,
        "transition_mask": transition_mask,
        "required_transition_mask": required_mask,
        "missing_required_transition_mask": missing_required_mask,
        "all_16_channels_moved": (transition_mask & 0xFFFF) == 0xFFFF,
        "all_masked_channels_moved": (transition_mask & bit_mask) == bit_mask,
        "preview_hex": [f"0x{value:04x}" for value in preview],
        "errors": errors,
        "ok": bool(low_contiguous) and bad_count == 0 and
              missing_required_mask == 0 and checked > 0,
    }


def validate_counter_ber_words(words, kind, discard_samples=16,
                               max_reported_errors=16, bit_mask=0xFFFF,
                               phase_probe_samples=65536):
    if kind not in ("counter16", "gray16"):
        raise ValueError(f"unsupported counter BER kind: {kind}")
    bit_mask &= 0xFFFF
    if bit_mask == 0:
        bit_mask = 0xFFFF
    if kind == "gray16" and bit_mask != 0xFFFF:
        raise ValueError("masked gray16 BER validation is not supported")
    low_width = low_contiguous_mask_width(bit_mask)
    if low_width is None:
        raise ValueError("counter BER validation requires a low-contiguous bit mask")
    counter_mask = (1 << low_width) - 1
    bit_count = bit_mask.bit_count()

    checked_words = []
    for sample_index, word in enumerate(words):
        if sample_index < discard_samples:
            continue
        checked_words.append((sample_index, word & bit_mask))

    if not checked_words:
        return {
            "kind": kind,
            "bit_mask": bit_mask,
            "discard_samples": int(discard_samples),
            "checked_samples": 0,
            "sample_error_count": 0,
            "bit_error_count": 0,
            "total_bits": 0,
            "bit_error_rate": 0.0,
            "bit_error_rate_ppm": 0,
            "sample_error_rate_ppm": 0,
            "phase": 0,
            "phase_support_count": 0,
            "phase_probe_count": 0,
            "errors": [],
            "ok": False,
        }

    phase_votes = Counter()
    probe_count = min(len(checked_words), max(1, int(phase_probe_samples)))
    for rel_index, (_, word) in enumerate(checked_words[:probe_count]):
        observed_binary = gray16_to_binary(word) if kind == "gray16" else word
        phase_votes[(observed_binary - rel_index) & counter_mask] += 1
    phase, phase_support = phase_votes.most_common(1)[0]

    sample_errors = 0
    bit_errors = 0
    errors = []
    preview = []
    for rel_index, (sample_index, word) in enumerate(checked_words):
        counter_value = (phase + rel_index) & counter_mask
        expected = (binary_to_gray16(counter_value)
                    if kind == "gray16" else counter_value) & bit_mask
        diff = (word ^ expected) & bit_mask
        if len(preview) < 16:
            preview.append(word)
        if diff:
            sample_errors += 1
            diff_bits = diff.bit_count()
            bit_errors += diff_bits
            if len(errors) < max_reported_errors:
                errors.append({
                    "sample_index": int(sample_index),
                    "relative_index": int(rel_index),
                    "expected": int(expected),
                    "actual": int(word),
                    "xor": int(diff),
                    "bit_errors": int(diff_bits),
                })

    checked = len(checked_words)
    total_bits = checked * bit_count
    ber = float(bit_errors) / float(total_bits) if total_bits else 0.0
    return {
        "kind": kind,
        "bit_mask": bit_mask,
        "discard_samples": int(discard_samples),
        "checked_samples": int(checked),
        "sample_error_count": int(sample_errors),
        "bit_error_count": int(bit_errors),
        "total_bits": int(total_bits),
        "bit_error_rate": ber,
        "bit_error_rate_ppm": int((bit_errors * 1000000) / total_bits) if total_bits else 0,
        "sample_error_rate_ppm": int((sample_errors * 1000000) / checked) if checked else 0,
        "phase": int(phase),
        "phase_support_count": int(phase_support),
        "phase_probe_count": int(probe_count),
        "preview_hex": [f"0x{value:04x}" for value in preview],
        "errors": errors,
        "ok": bool(checked > 0 and bit_errors == 0),
    }


def validate_prle_continuity_words(words, kind, discard_samples=16,
                                   max_reported_errors=16, bit_mask=0xFFFF,
                                   max_repeat=1):
    if kind == "counter16":
        return validate_counter_words(
            words, kind, discard_samples=discard_samples,
            max_reported_errors=max_reported_errors,
            bit_mask=bit_mask,
            max_repeat=max_repeat)
    if kind != "gray16":
        raise ValueError(f"unsupported PRLE continuity kind: {kind}")

    prev_word = None
    prev_binary = None
    total_samples = 0
    checked = 0
    duplicate_count = 0
    gray_hamming_bad_count = 0
    binary_step_bad_count = 0
    transition_mask = 0
    errors = []
    preview = []

    for word in words:
        word &= 0xFFFF
        if len(preview) < 16:
            preview.append(word)
        binary = gray16_to_binary(word)
        if total_samples < discard_samples:
            total_samples += 1
            prev_word = None
            prev_binary = None
            continue
        if prev_word is not None:
            diff = (word ^ prev_word) & 0xFFFF
            gray_hamming = diff.bit_count()
            binary_step = (binary - prev_binary) & 0xFFFF
            transition_mask |= diff
            checked += 1
            bad = False
            if gray_hamming != 1:
                gray_hamming_bad_count += 1
                bad = True
                if gray_hamming == 0:
                    duplicate_count += 1
            if binary_step != 1:
                binary_step_bad_count += 1
            if bad and len(errors) < max_reported_errors:
                errors.append({
                    "sample_index": total_samples,
                    "prev_word": prev_word,
                    "word": word,
                    "prev_binary": prev_binary,
                    "binary": binary,
                    "binary_step": binary_step,
                    "gray_hamming": gray_hamming,
                })
        prev_word = word
        prev_binary = binary
        total_samples += 1

    required_mask = required_counter_transition_mask(checked)
    missing_required_mask = required_mask & ~transition_mask
    return {
        "kind": kind,
        "discard_samples": int(discard_samples),
        "total_samples": total_samples,
        "checked_samples": checked,
        "bad_count": gray_hamming_bad_count,
        "duplicate_count": duplicate_count,
        "jump_count": gray_hamming_bad_count - duplicate_count,
        "gray_hamming_bad_count": gray_hamming_bad_count,
        "binary_step_bad_count": binary_step_bad_count,
        "transition_mask": transition_mask,
        "required_transition_mask": required_mask,
        "missing_required_transition_mask": missing_required_mask,
        "all_16_channels_moved": (transition_mask & 0xFFFF) == 0xFFFF,
        "preview_hex": [f"0x{value:04x}" for value in preview],
        "errors": errors,
        "ok": gray_hamming_bad_count == 0 and missing_required_mask == 0 and checked > 0,
    }


def parse_counter_mask(value):
    if value is None:
        return None
    text = str(value).strip().lower()
    if not text or text == "auto":
        return None
    return int(text, 0) & 0xFFFF


def prle_counter_mask_from_channel_map(channel_map):
    if not channel_map:
        return 0xFFFF
    mask = int(channel_map.get("resolved_enabled_mask") or 0)
    if mask == 0:
        mask = int(channel_map.get("valid_logical_mask") or 0)
    return (mask & 0xFFFF) or 0xFFFF


def resolve_counter_mask(args, channel_map=None):
    explicit = parse_counter_mask(getattr(args, "counter_mask", None))
    if explicit is not None:
        return explicit or 0xFFFF
    if channel_map is not None:
        return prle_counter_mask_from_channel_map(channel_map)
    return 0xFFFF


def annotate_prle_continuity_errors(continuity_info, frame_infos):
    if not continuity_info or not frame_infos:
        return []
    annotated = []
    frame_index = 0
    for error in continuity_info.get("errors", []):
        sample_index = int(error.get("sample_index", -1))
        while (frame_index + 1 < len(frame_infos) and
               int(frame_infos[frame_index]["sample_end"]) <= sample_index):
            frame_index += 1
        info = frame_infos[frame_index]
        if not (int(info["sample_base"]) <= sample_index < int(info["sample_end"])):
            annotated.append(dict(error, frame_match=False))
            continue
        frame_sample = sample_index - int(info["sample_base"])
        annotated.append(dict(
            error,
            frame_match=True,
            frame_sequence=int(info["frame_sequence"]),
            block_sequence=int(info["block_sequence"]),
            block_idx=int(info["block_idx"]),
            frame_sample=frame_sample,
            frame_sample_count=int(info["sample_count"]),
            sample_base=int(info["sample_base"]),
            sample_end=int(info["sample_end"]),
            first_word=info.get("first_word"),
            last_word=info.get("last_word"),
        ))
    return annotated


def sr_to_dsview_converter_path():
    repo_root = os.path.abspath(
        os.path.join(os.path.dirname(__file__), "..", "..", "..")
    )
    return os.path.join(repo_root, "skill", "sr_to_dsview_fast.py")


def maybe_convert_sigrok_sr_to_dsview(sr_path):
    converter = sr_to_dsview_converter_path()
    if not os.path.isfile(converter):
        print(
            f"DSView DSL conversion skipped: converter not found: {converter}",
            file=sys.stderr,
        )
        return None

    dsl_path = os.path.splitext(str(sr_path))[0] + ".dsl"
    ensure_output_parent_dir(dsl_path)
    cmd = [
        sys.executable,
        converter,
        str(sr_path),
        "-o",
        dsl_path,
        "--force",
    ]
    proc = subprocess.run(
        cmd,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
    )
    if proc.returncode != 0:
        print(
            "DSView DSL conversion failed: "
            f"sr={sr_path} dsl={dsl_path} rc={proc.returncode}",
            file=sys.stderr,
        )
        if proc.stderr:
            print(proc.stderr.rstrip(), file=sys.stderr)
        return None

    print(f"dsview-dsl: output={dsl_path}")
    return dsl_path


def write_sigrok_sr(path, logic_data, sample_rate_hz, channel_count=16):
    path = waveform_output_path(path)
    ensure_output_parent_dir(path)
    probes = "\n".join(f"probe{i + 1}=D{i}" for i in range(channel_count))
    metadata = (
        "[global]\n"
        "sigrok version=0.6.0-git-hbprobe\n\n"
        "[device 1]\n"
        "capturefile=logic-1\n"
        f"total probes={channel_count}\n"
        f"samplerate={int(sample_rate_hz)} Hz\n"
        "total analog=0\n"
        f"{probes}\n"
        "unitsize=2\n"
    )
    with zipfile.ZipFile(path, "w", compression=zipfile.ZIP_STORED) as zf:
        zf.writestr("version", "2")
        zf.writestr("metadata", metadata)
        zf.writestr("logic-1-1", logic_data)
    maybe_convert_sigrok_sr_to_dsview(path)
    return path


def waveform_output_path(path, prefix="hb"):
    if not path:
        return path
    text = os.fspath(path)
    if text == "-":
        return text
    if not os.path.isabs(text) and not os.path.dirname(text):
        text = os.path.join("capture", text)
    if prefix:
        dirname, basename = os.path.split(text)
        if basename and not basename.startswith(("hb_", "ds_")):
            text = os.path.join(dirname, f"{prefix}_{basename}")
    return text


def ensure_output_parent_dir(path):
    if not path or os.fspath(path) == "-":
        return
    parent = os.path.dirname(os.path.abspath(os.fspath(path)))
    if parent:
        os.makedirs(parent, exist_ok=True)


def run_sigrok_decoder(sr_path, decoder_spec):
    if not decoder_spec:
        return 0
    cmd = ["sigrok-cli", "-i", sr_path, "-P", decoder_spec]
    print("sigrok-cli:", " ".join(cmd))
    proc = subprocess.run(cmd, text=True, check=False)
    if proc.returncode:
        print(f"sigrok-cli exited with {proc.returncode}", file=sys.stderr)
    return proc.returncode


def raw_16x4_file_to_sr(raw_path, sr_path, sample_rate_hz, decoder_spec=None):
    with open(raw_path, "rb") as f:
        raw = f.read()
    logic = decode_16x4_group_major_to_sigrok_logic(raw)
    sr_path = write_sigrok_sr(sr_path, logic, sample_rate_hz, 16)
    print(
        f"sigrok-sr: input={raw_path} raw_bytes={len(raw)} "
        f"samples={len(logic) // 2} output={sr_path}"
    )
    return run_sigrok_decoder(sr_path, decoder_spec)


def validate_square_channel(samples, sample_rate_hz, expected_freq_hz):
    if not samples:
        return {
            "samples": 0,
            "edges": 0,
            "measured_freq_hz": 0.0,
            "avg_half_period_samples": 0.0,
            "min_half_period_samples": 0,
            "max_half_period_samples": 0,
            "error_pct": 100.0,
        }

    edges = []
    last = samples[0]
    for idx, bit in enumerate(samples[1:], 1):
        if bit != last:
            edges.append(idx)
            last = bit

    if len(edges) < 2:
        return {
            "samples": len(samples),
            "edges": len(edges),
            "measured_freq_hz": 0.0,
            "avg_half_period_samples": 0.0,
            "min_half_period_samples": 0,
            "max_half_period_samples": 0,
            "error_pct": 100.0,
        }

    intervals = [b - a for a, b in zip(edges, edges[1:])]
    avg_half = sum(intervals) / len(intervals)
    measured_freq = sample_rate_hz / (2.0 * avg_half)
    error_pct = abs(measured_freq - expected_freq_hz) * 100.0 / expected_freq_hz
    return {
        "samples": len(samples),
        "edges": len(edges),
        "measured_freq_hz": measured_freq,
        "avg_half_period_samples": avg_half,
        "min_half_period_samples": min(intervals),
        "max_half_period_samples": max(intervals),
        "error_pct": error_pct,
    }


def validate_raw_pattern(raw, sample_rate_hz):
    channels = decode_group_major_channels(raw, 4)
    expected = [
        ("GPIO26->LA0", 1, 20_000_000),
        ("GPIO27->LA1", 2, 10_000_000),
        ("GPIO28->LA2", 4, 5_000_000),
        ("GPIO29->LA3", 8, 2_500_000),
    ]
    results = []
    for idx, (name, half_period, freq) in enumerate(expected):
        result = validate_square_channel(channels[idx], sample_rate_hz, freq)
        result.update({"name": name, "half_period": half_period, "freq_hz": freq})
        results.append(result)
    return results


def la_raw_pattern_verify(args):
    dev = find_device(INTERFACE_LA, claim=False, configure=False)
    target_bytes = args.target_bytes or 512 * 1024
    read_bytes = args.read_bytes or 64 * 1024
    ctrl_la_raw_mem_release(dev)
    ctrl_la_pattern_clock_start(dev, args.base_hz)
    status = {}
    raw = b""
    try:
        ctrl_la_raw_mem_set_format(dev, 16, LA_RLE_LAYOUTS["16x4"])
        ctrl_la_raw_mem_set_target(dev, target_bytes, True)
        ctrl_la_raw_mem_set_rx_bytes(dev, args.rx_bytes)
        ctrl_la_raw_mem_set_direct_buffer(dev, args.buffer_bytes)
        ctrl_la_raw_mem_set_setup_only(dev, False)
        ctrl_la_raw_mem_start(dev, "direct-psram-dma", args.sample_rate_hz, args.timeout_ms)
        deadline = time.monotonic() + max(args.seconds, 1.0)
        status = ctrl_la_status(dev)
        while not status.get("raw_mem_capture_done") and time.monotonic() < deadline:
            time.sleep(0.01)
            status = ctrl_la_status(dev)
        if not status.get("raw_mem_capture_done") and status.get("active"):
            ctrl_la_raw_mem_stop(dev)
            status = ctrl_la_status(dev)
        available = min(
            int(status.get("raw_mem_bytes_observed") or 0),
            int(status.get("raw_mem_payload_size") or 0),
            int(read_bytes),
        )
        available &= ~7
        raw = ctrl_la_raw_mem_read(dev, 0, available, args.control_chunk_size)
    finally:
        ctrl_la_pattern_clock_stop(dev)

    validate_bytes = min(len(raw), args.rx_bytes)
    validate_bytes &= ~7
    validate_raw = raw[:validate_bytes]
    results = validate_raw_pattern(validate_raw, args.sample_rate_hz)
    passed = all(item["error_pct"] <= args.max_error_pct for item in results)
    print("la-raw-pattern-status:", status)
    print(
        f"raw_read_bytes={len(raw)} samples={(len(raw) // 8) * 4} "
        f"validate_bytes={len(validate_raw)} validate_samples={(len(validate_raw) // 8) * 4} "
        f"pass={int(passed)} max_error_pct={args.max_error_pct}"
    )
    for item in results:
        print(
            f"{item['name']} freq={item['freq_hz']} half_period={item['half_period']} "
            f"measured_freq={item['measured_freq_hz']:.1f} "
            f"freq_error_pct={item['error_pct']:.3f} edges={item['edges']} "
            f"avg_half_samples={item['avg_half_period_samples']:.3f} "
            f"min_half={item['min_half_period_samples']} max_half={item['max_half_period_samples']}"
        )
    if not passed:
        raise SystemExit(2)


def la_bench_raw_mem(args):
    if args.mode not in ("count", "copy-psram", "direct-internal-dma", "direct-psram-dma"):
        raise SystemExit(
            "la-bench-raw-mem requires --mode count, copy-psram, "
            "direct-internal-dma, or direct-psram-dma"
        )
    dev = find_device(INTERFACE_LA, claim=False, configure=False)
    data_width, layout, layout_name = raw_mem_format_from_args(args, 16, "16x4")
    ctrl_la_raw_mem_set_format(dev, data_width, layout)
    ctrl_la_raw_mem_set_clock(dev, args.rx_clock, args.rx_clk_gpio,
                              args.rx_sample_edge)
    target_bytes = args.target_bytes or 0
    ctrl_la_raw_mem_set_target(dev, target_bytes, args.auto_stop)
    ctrl_la_raw_mem_set_rx_bytes(dev, args.rx_bytes)
    if args.mode == "copy-psram":
        ctrl_la_raw_mem_set_buffer(dev, args.buffer_bytes)
    elif args.mode in ("direct-internal-dma", "direct-psram-dma"):
        ctrl_la_raw_mem_set_direct_buffer(dev, args.buffer_bytes)
    ctrl_la_raw_mem_set_setup_only(dev, args.setup_only)
    start_error = None
    try:
        ctrl_la_raw_mem_start(dev, args.mode, args.sample_rate_hz, args.timeout_ms)
    except usb.core.USBError as exc:
        start_error = exc
    if not args.quiet:
        print("la-bench-raw-mem-start:", ctrl_la_status(dev))
    if start_error is not None:
        status = ctrl_la_status(dev)
    elif args.setup_only:
        time.sleep(0.05)
    elif args.auto_stop:
        deadline = time.monotonic() + max(args.seconds, 1.0)
        status = ctrl_la_status(dev)
        while not status.get("raw_mem_capture_done") and time.monotonic() < deadline:
            time.sleep(0.01)
            status = ctrl_la_status(dev)
        if not status.get("raw_mem_capture_done") and status.get("active"):
            ctrl_la_raw_mem_stop(dev)
    else:
        time.sleep(args.seconds)
        ctrl_la_raw_mem_stop(dev)
    status = ctrl_la_status(dev)
    if start_error is not None:
        print(f"la-bench-raw-mem-start-error: {start_error}")
    print("la-bench-raw-mem-stop:", status)
    print(
        f"mode={args.mode} data_width={data_width} layout={layout_name} "
        f"rx_clock={args.rx_clock} rx_clk_gpio={args.rx_clk_gpio if args.rx_clock == 'external' else -1} "
        f"rx_sample_edge={args.rx_sample_edge} "
        f"sample_rate={args.sample_rate_hz} seconds={args.seconds:.3f} "
        f"rx_bytes={status.get('raw_mem_rx_bytes')} "
        f"target={status.get('raw_mem_target_bytes')} auto_stop={status.get('raw_mem_auto_stop')} "
        f"reason={status.get('raw_mem_auto_stop_reason')} done={status.get('raw_mem_capture_done')} "
        f"expected={status.get('raw_mem_bytes_expected')} "
        f"captured={status.get('raw_mem_bytes_captured')} "
        f"raw_mem_Bps={status.get('raw_mem_bytes_per_sec')} "
        f"effective_Bps={status.get('raw_mem_effective_bytes_per_sec')} "
        f"duration_us={status.get('raw_mem_capture_duration_us')} "
        f"observed={status.get('raw_mem_bytes_observed')} "
        f"partial_Bps={status.get('partial_bytes_per_sec')} "
        f"copy_bytes={status.get('raw_mem_copy_bytes_total')} "
        f"copy_Bps={status.get('raw_mem_copy_bytes_per_sec')} "
        f"buffer={status.get('raw_mem_buffer_bytes')} "
        f"direct={status.get('raw_mem_direct_mode')} "
        f"indirect_mount={status.get('raw_mem_indirect_mount')} "
        f"payload=0x{status.get('raw_mem_payload_addr', 0):08x}/"
        f"{status.get('raw_mem_payload_size')} "
        f"payload_caps=0x{status.get('raw_mem_payload_caps', 0):08x} "
        f"setup_stage={status.get('raw_mem_setup_stage')} "
        f"setup_err=0x{status.get('raw_mem_setup_error', 0):08x}@"
        f"{status.get('raw_mem_setup_error_line')} "
        f"alloc_ok={status.get('raw_mem_payload_alloc_ok')} "
        f"psram_free/largest_before={status.get('raw_mem_psram_free_before')}/"
        f"{status.get('raw_mem_psram_largest_before')} "
        f"psram_free/largest_after={status.get('raw_mem_psram_free_after_alloc')}/"
        f"{status.get('raw_mem_psram_largest_after_alloc')} "
        f"receive_enter/result={status.get('raw_mem_receive_call_entered')}/"
        f"0x{status.get('raw_mem_receive_call_result', 0):08x} "
        f"first_cb={status.get('raw_mem_first_callback_seen')} "
        f"desc_est={status.get('raw_mem_est_descriptor_count')}x"
        f"{status.get('raw_mem_est_descriptor_max_len')} "
        f"edata_min/max=0x{status.get('raw_mem_edata_addr_min', 0):08x}/"
        f"0x{status.get('raw_mem_edata_addr_max', 0):08x} "
        f"edata_oor={status.get('raw_mem_edata_out_of_range_count')} "
        f"wraps={status.get('raw_mem_descriptor_wrap_count')} "
        f"buffer_overflow={status.get('raw_mem_buffer_overflow')} "
        f"late_cb={status.get('raw_mem_late_callbacks_after_full')} "
        f"stop_isr/task={status.get('raw_mem_stop_requested_from_isr')}/"
        f"{status.get('raw_mem_stop_completed_by_task')} "
        f"rx_overflow={status.get('rx_overflow')} "
        f"callbacks={status.get('partial_callback_count')} "
        f"block_min/avg/max={status.get('partial_min_bytes')}/"
        f"{status.get('partial_avg_bytes')}/{status.get('partial_max_bytes')} "
        f"callback_avg/max_us={status.get('callback_avg_us')}/"
        f"{status.get('callback_max_us')} "
        f"checksum=0x{status.get('raw_mem_checksum', 0):08x}"
    )
    print(
        "raw-mem-rate-accounting:",
        f"theoretical={rate3(status.get('raw_mem_theoretical_bytes_per_sec'))}",
        f"callback_window={rate3(status.get('raw_mem_callback_window_bytes_per_sec'))}",
        f"start_to_stop_request={rate3(status.get('raw_mem_start_to_stop_request_bytes_per_sec'))}",
        f"start_to_done={rate3(status.get('raw_mem_start_to_done_bytes_per_sec'))}",
    )
    print(
        "raw-mem-timing:",
        f"start_call_us={status.get('raw_mem_start_call_us')}",
        f"first_callback_us={status.get('raw_mem_first_callback_us')}",
        f"last_callback_us={status.get('raw_mem_last_callback_us')}",
        f"stop_request_us={status.get('raw_mem_stop_request_us')}",
        f"stop_done_us={status.get('raw_mem_stop_done_us')}",
        f"bytes_first_cb={status.get('raw_mem_bytes_at_first_callback')}",
        f"bytes_last_cb={status.get('raw_mem_bytes_at_last_callback')}",
        "callback_window_bytes=bytes_last_cb-bytes_first_cb "
        "(excludes the first completed callback block and includes the last callback block)",
    )


def la_word_rle_bench(args):
    dev = find_device(INTERFACE_LA, claim=False, configure=False)
    layout_name = args.rle_layout
    layout = LA_RLE_LAYOUTS[layout_name]
    data_width = 8 if layout_name == "8x8" else 16
    word_paths = {
        "channel-major-direct": 0,
        "cpu-deinterleave-bs": 1,
        "dma2d-4bpp-gather": 2,
        "dma2d-pair-gather": 3,
        "group-word-direct": 4,
        "group-word-direct-dual": 5,
        "group-word-direct-dual-entropy": 6,
        "pair-word-direct": 7,
        "pair-word-direct-dual-entropy": 8,
        "cpu-channel-major-pack": 9,
        "prle-pair-frame-ab": 10,
        "quad-word-direct": 11,
        "quad-word-direct-dual-entropy": 12,
    }
    ctrl_la_raw_mem_set_format(dev, data_width, layout)
    ctrl_la_word_rle_bench_config(dev, 1, args.word_bits)
    ctrl_la_word_rle_bench_config(dev, 2, args.word_iterations)
    ctrl_la_word_rle_bench_config(dev, 3, args.sample_rate_hz)
    ctrl_la_word_rle_bench_config(dev, 4, args.active_channels)
    ctrl_la_word_rle_bench_config(dev, 5, args.word_buffer_bytes)
    ctrl_la_word_rle_bench_config(dev, 6, args.spi_clock_hz)
    ctrl_la_word_rle_bench_config(dev, 7, args.spi_burst_bytes)
    ctrl_la_word_rle_bench_config(dev, 8, args.spi_gap_bits)
    ctrl_la_word_rle_bench_config(dev, 9, word_paths[args.word_path])
    info = ctrl_la_word_rle_bench(dev, max(args.timeout_ms, 30000))
    print("la-word-rle-bench:", info)
    if info["last_error"] != 0:
        return

    if args.word_path.startswith("pair-word"):
        logical_lane_count = (info["active_channels"] + 1) // 2
    elif args.word_path.startswith("quad-word"):
        logical_lane_count = (info["active_channels"] + 3) // 4
    else:
        logical_lane_count = info["active_channels"]
    print(
        f"synthetic=spi-dense internal_ram=1 word_path={args.word_path} "
        f"data_width={info['data_width']} layout={layout_name} "
        f"word_bits={info['word_bits']} iterations={info['iterations']} "
        f"sample_rate={hz3(info['sample_rate_hz'])} spi_clock={hz3(args.spi_clock_hz)} "
        f"active_channels={info['active_channels']} lanes={logical_lane_count} "
        f"burst={args.spi_burst_bytes}B gap={args.spi_gap_bits}bits"
    )
    print(
        f"buffer payload={info['payload_size']}B observed={info['bytes_observed']}B "
        f"scanned={info['bytes_scanned']}B wraps={info['descriptor_wrap_count']} "
        f"edata_oor={info['edata_out_of_range_count']} checksum=0x{info['checksum']:08x}"
    )
    print(
        f"transform path_id={info['word_path_id']} match={info['transform_match']} "
        f"mismatch={info['transform_mismatch_index']} "
        f"expected=0x{info['transform_expected']:02x} actual=0x{info['transform_actual']:02x} "
        f"dma2d_desc={info['dma2d_descriptor_count']} "
        f"dma2d_pbyte={info['dma2d_pbyte']} dma2d_mb={info['dma2d_mb_size']}"
    )
    print(
        f"shape groups={info['group_count']} samples={info['sample_count']} "
        f"channel_bytes={info['channel_bytes']} word_bytes={info['word_bytes']} "
        f"words/ch={info['word_count_per_channel']} total_words={info['total_words']}"
    )
    if args.word_path == "prle-pair-frame-ab":
        print(
            f"prle-frame-ab pairs rle={info['rle_channel_count']} "
            f"mask=0x{info['rle_channel_mask']:02x} raw={info['raw_channel_count']} "
            f"mask=0x{info['raw_channel_mask']:02x} "
            f"payload raw={info['raw_payload_len']}B "
            f"frame_current={info['frame_current_len']}B "
            f"frame_exact={info['frame_exact_len']}B "
            f"ratio={info['compression_ratio_x1000'] / 1000:.3f}x"
        )
        print(
            "prle-frame-ab timing "
            f"current_compact={info['frame_current_avg_us']}/"
            f"{info['frame_current_max_us']}us "
            f"exact_two_pass={info['frame_exact_avg_us']}/"
            f"{info['frame_exact_max_us']}us "
            f"exact_plan={info['frame_exact_plan_avg_us']}/"
            f"{info['frame_exact_plan_max_us']}us "
            f"exact_emit={info['frame_exact_emit_avg_us']}/"
            f"{info['frame_exact_emit_max_us']}us "
            f"speedup={info['frame_exact_speedup_x1000'] / 1000:.3f}x "
            f"interval={info['block_interval_us']}us "
            f"margin={info['realtime_margin_x1000'] / 1000:.3f}x "
            f"match={info['transform_match']}"
        )
        return
    logical_lanes = info["rle_channel_count"] + info["raw_channel_count"]
    if logical_lanes == 0:
        logical_lanes = info["active_channels"]
    print(
        f"words zero={info['all_zero_words']} one={info['all_one_words']} "
        f"mixed={info['mixed_words']} word_changes={info['word_change_count']} "
        f"runs min/avg/max={info['min_channel_runs']}/"
        f"{info['total_run_count'] / max(1, logical_lanes):.1f}/"
        f"{info['max_channel_runs']} "
        f"ch0={info['ch0_runs']} ch1={info['ch1_runs']} "
        f"ch2={info['ch2_runs']} ch3={info['ch3_runs']}"
    )
    if args.word_path.startswith("pair-word"):
        lane_label = "pairs"
    elif args.word_path.startswith("quad-word"):
        lane_label = "quads"
    else:
        lane_label = "channels"
    print(
        f"{lane_label} "
        f"rle={info['rle_channel_count']} mask=0x{info['rle_channel_mask']:04x} "
        f"raw={info['raw_channel_count']} mask=0x{info['raw_channel_mask']:04x} "
        f"payload raw={info['raw_payload_len']}B rle_est={info['rle_payload_len']}B "
        f"ratio={info['compression_ratio_x1000'] / 1000:.3f}x"
    )
    print(
        f"time scan={info['scan_avg_us']}/{info['scan_max_us']}us "
        f"total={info['scan_total_us']}us scan_rate={rate3(info['scan_bytes_per_sec'])} "
        f"{'bs_loopback' if args.word_path == 'cpu-deinterleave-bs' else 'rle_only'}="
        f"{info['rle_only_avg_us']}/{info['rle_only_max_us']}us "
        f"{'bs_rate' if args.word_path == 'cpu-deinterleave-bs' else 'rle_rate'}="
        f"{rate3(info['rle_only_bytes_per_sec'])} "
        f"{'cpu_deint' if args.word_path == 'cpu-deinterleave-bs' else 'dma2d_gather' if args.word_path in ('dma2d-4bpp-gather', 'dma2d-pair-gather') else 'cpu_pack' if args.word_path == 'cpu-channel-major-pack' else 'copy'}="
        f"{info['copy_avg_us']}/{info['copy_max_us']}us "
        f"block_interval={info['block_interval_us']}us "
        f"margin={info['realtime_margin_x1000'] / 1000:.3f}x"
    )


def la_capture_raw_buffer(args):
    dev = find_device(INTERFACE_LA, claim=False, configure=False)
    if args.trigger not in ("none", "gpio", "pc"):
        raise SystemExit("la-capture-raw-buffer requires --trigger none, gpio, or pc")
    trigger_window_enabled = trigger_window_requested(args)
    payload_bytes = int(args.payload_bytes)
    if payload_bytes <= 0:
        raise SystemExit("--payload-bytes must be positive")
    data_width, layout, layout_name = raw_mem_format_from_args(args, 16, "16x4")
    bytes_per_sample = (data_width + 7) // 8
    if args.target_bytes:
        target_bytes = int(args.target_bytes)
        requested_target_bytes = target_bytes
    else:
        requested_target_bytes = int(args.seconds * args.sample_rate_hz * bytes_per_sample)
        target_bytes = requested_target_bytes
        if target_bytes <= 0:
            target_bytes = payload_bytes
            requested_target_bytes = target_bytes
        target_bytes = min(target_bytes, payload_bytes)
        target_bytes &= ~63
    if target_bytes <= 0:
        raise SystemExit("--target-bytes or --seconds must request a non-zero capture")

    ctrl_la_raw_mem_release(dev)
    ctrl_la_raw_mem_set_format(dev, data_width, layout)
    ctrl_la_raw_mem_set_clock(dev, args.rx_clock, args.rx_clk_gpio,
                              args.rx_sample_edge)
    ctrl_la_raw_mem_set_target(dev, target_bytes, True)
    ctrl_la_raw_mem_set_rx_bytes(dev, args.rx_bytes)
    ctrl_la_raw_mem_set_direct_buffer(dev, payload_bytes)
    ctrl_la_raw_mem_set_setup_only(dev, False)

    start_error = None
    try:
        ctrl_la_raw_mem_start(dev, "direct-psram-dma", args.sample_rate_hz, args.timeout_ms)
        if args.trigger == "gpio":
            trigger_stop_post_samples = max(0, int(args.post_samples))
            if trigger_window_enabled:
                trigger_stop_post_samples += 2 * max(0, int(args.trigger_search_margin_samples))
            ctrl_la_gpio_trigger_set_post_bytes(
                dev, trigger_stop_post_samples * bytes_per_sample
            )
            ctrl_la_gpio_trigger_start(
                dev, "capture", args.trigger_channel, args.edge,
                trigger_gpio=args.trigger_gpio,
                debug_toggle_gpio=args.debug_toggle_gpio,
            )
    except usb.core.USBError as exc:
        start_error = exc

    if not args.quiet:
        print("la-capture-raw-buffer-start:", ctrl_la_status(dev))

    status = ctrl_la_status(dev)
    deadline = time.monotonic() + max(args.seconds, 1.0)
    while start_error is None and not status.get("raw_mem_capture_done") and time.monotonic() < deadline:
        time.sleep(0.01)
        status = ctrl_la_status(dev)
    if start_error is None and not status.get("raw_mem_capture_done") and status.get("active"):
        ctrl_la_raw_mem_stop(dev)
        time.sleep(0.02)
    if args.trigger == "gpio":
        ctrl_la_gpio_trigger_stop(dev)
    status = ctrl_la_status(dev)

    if start_error is not None:
        print(f"la-capture-raw-buffer-start-error: {start_error}")

    observed = int(status.get("raw_mem_bytes_observed") or 0)
    partial_total = int(status.get("partial_bytes_total") or 0)
    payload_size = int(status.get("raw_mem_payload_size") or payload_bytes)
    bounded = int(status.get("raw_mem_target_bytes") or target_bytes) <= payload_size
    wraps = int(status.get("raw_mem_descriptor_wrap_count") or 0)
    late_callbacks = int(status.get("raw_mem_late_callbacks_after_full") or 0)
    buffer_overflow = int(status.get("raw_mem_buffer_overflow") or 0)
    total_dma_bytes = max(partial_total, observed)
    physical_overwritten = total_dma_bytes > payload_size
    no_data = observed == 0
    readback_safe = bounded and not physical_overwritten and buffer_overflow == 0 and not no_data
    if readback_safe:
        validity = "valid bounded burst"
        if wraps:
            validity += " (descriptor address wrapped, segment order preserved)"
    else:
        validity = "circular overwritten view"
        if no_data:
            validity += " (no payload observed)"
        elif physical_overwritten:
            validity += " (payload overwritten after stop request)"
        elif buffer_overflow:
            validity += " (segment/buffer overflow)"
    result_class = la_raw_buffer_result_class(
        status,
        readback_safe,
        physical_overwritten,
        no_data,
        requested_target_bytes,
        target_bytes,
    )

    print("la-capture-raw-buffer-stop:", status)
    print(
        "raw-buffer-summary:",
        f"result_class={result_class}",
        f"data_width={data_width}",
        f"layout={layout_name}",
        f"rx_clock={args.rx_clock}",
        f"rx_clk_gpio={args.rx_clk_gpio if args.rx_clock == 'external' else -1}",
        f"rx_sample_edge={args.rx_sample_edge}",
        f"sample_rate_hz={status.get('sample_rate_hz')}",
        f"theoretical={rate3(status.get('raw_mem_theoretical_bytes_per_sec'))}",
        f"callback_window={rate3(status.get('raw_mem_callback_window_bytes_per_sec'))}",
        f"start_to_done={rate3(status.get('raw_mem_start_to_done_bytes_per_sec'))}",
        f"payload_bytes={status.get('raw_mem_payload_size')}",
        f"requested_target_bytes={requested_target_bytes}",
        f"target_bytes={status.get('raw_mem_target_bytes')}",
        f"target_le_payload={int(bounded)}",
        f"rx_overflow={status.get('rx_overflow')}",
        f"edata_out_of_range={status.get('raw_mem_edata_out_of_range_count')}",
        f"descriptor_wrap_count={status.get('raw_mem_descriptor_wrap_count')}",
        f"partial_bytes_total={partial_total}",
        f"late_callbacks={late_callbacks}",
        f"buffer_overflow={buffer_overflow}",
        f"setup_stage={status.get('raw_mem_setup_stage')}",
        f"setup_error=0x{status.get('raw_mem_setup_error', 0):08x}@{status.get('raw_mem_setup_error_line')}",
        f"capture_done={status.get('raw_mem_capture_done')}",
        f"validity='{validity}'",
        f"readback_safe={int(readback_safe)}",
        f"direct_mode={status.get('raw_mem_direct_mode')}",
        f"indirect_mount={status.get('raw_mem_indirect_mount')}",
        f"observed={observed}",
        f"total_dma_bytes={total_dma_bytes}",
        f"checksum=0x{status.get('raw_mem_checksum', 0):08x}",
    )
    if no_data:
        print(
            "raw-buffer-warning:",
            "capture completed without any partial callback data; setup success alone is not a valid capture.",
        )
    if late_callbacks:
        print(
            "raw-buffer-warning:",
            f"late_callbacks_after_full={late_callbacks}",
            "DMA continued until the stop task disabled PARLIO.",
        )
    if physical_overwritten:
        print(
            "raw-buffer-warning:",
            f"total_dma_bytes={total_dma_bytes} exceeds payload_bytes={payload_size};",
            "recorded logical segments may point to overwritten payload memory.",
        )
    if args.trigger == "gpio":
        print(
            "gpio-trigger:",
            f"count={status.get('gpio_trigger_count')}",
            f"same_pad={status.get('gpio_trigger_same_pad')}",
            f"gpio={status.get('gpio_trigger_gpio')}",
            f"bytes_snapshot={status.get('gpio_trigger_bytes_snapshot')}",
            f"stop_requested={status.get('gpio_trigger_stop_requested')}",
            f"stop_completed={status.get('gpio_trigger_stop_completed')}",
            f"isr_to_task_us={status.get('gpio_trigger_latency_isr_to_task_us')}",
        )

    readback_bytes = 0
    readback_offset = 0
    raw_readback = b""
    effective_read_window = args.read_window
    effective_read_all = args.read_all
    if trigger_window_enabled and effective_read_window == "none":
        effective_read_window = "first"
        effective_read_all = True
    raw_output_path = waveform_output_path(args.output) if args.output else ""
    sr_output_path = waveform_output_path(args.sr_output) if args.sr_output else ""
    if trigger_window_enabled and not raw_output_path:
        stamp = time.strftime("%Y%m%d_%H%M%S")
        raw_output_path = waveform_output_path(
            f"capture/raw_trigger_ch{args.trigger_channel}_"
            f"{int(args.sample_rate_hz) // 1000}k_{stamp}.raw"
        )
    if trigger_window_enabled and not sr_output_path and raw_output_path:
        sr_output_path = os.path.splitext(raw_output_path)[0] + ".sr"
    if effective_read_window != "none":
        if not readback_safe:
            print(
                "raw-buffer-readback: refused because the direct DMA payload is not a safe "
                "bounded window; increase --payload-bytes or lower --target-bytes"
            )
            if args.output or args.sr_output:
                raise SystemExit(3)
            return {
                "mode": "direct-psram-raw-buffer",
                "status": status,
                "validity": validity,
                "result_class": result_class,
                "readback_safe": False,
                "readback_bytes": 0,
                "readback_offset": 0,
                "raw_output": raw_output_path,
                "sr_output": sr_output_path,
                "requested_target_bytes": requested_target_bytes,
                "target_bytes": target_bytes,
                "trigger_info": None,
            }
        available = min(
            int(status.get("raw_mem_bytes_observed") or 0),
            int(status.get("raw_mem_payload_size") or 0),
        )
        read_len = available if effective_read_all else min(int(args.read_bytes), available)
        read_len &= ~7
        if read_len <= 0:
            print("raw-buffer-readback: no aligned bytes available")
        else:
            if effective_read_window == "last":
                offset = max(0, available - read_len)
                offset &= ~7
            else:
                offset = 0
            readback_offset = offset
            raw_readback = ctrl_la_raw_mem_read(dev, offset, read_len, args.control_chunk_size)
            readback_bytes = len(raw_readback)
            if raw_output_path:
                ensure_output_parent_dir(raw_output_path)
                with open(raw_output_path, "wb") as f:
                    f.write(raw_readback)
                print(
                    f"raw-buffer-readback: window={effective_read_window} "
                    f"offset={offset} bytes={len(raw_readback)} output={raw_output_path}"
                )
            else:
                print(
                    f"raw-buffer-readback: window={effective_read_window} offset={offset} "
                    f"bytes={len(raw_readback)} no --output provided"
                )
            if sr_output_path:
                if data_width != 16 or layout != LA_RLE_LAYOUTS["16x4"]:
                    raise SystemExit("--sr-output currently supports raw layout 16x4 only")
                logic = decode_16x4_group_major_to_sigrok_logic(raw_readback)
                sr_output_path = write_sigrok_sr(sr_output_path, logic,
                                                 args.sample_rate_hz, 16)
                print(
                    f"sigrok-sr: raw_bytes={len(raw_readback)} samples={len(logic) // 2} "
                    f"output={sr_output_path}"
                )
                rc = run_sigrok_decoder(sr_output_path, args.sigrok_decode)
                if rc:
                    raise SystemExit(rc)
            elif args.sigrok_decode:
                print("--sigrok-decode ignored because --sr-output was not provided")
    elif args.output:
        print("raw-buffer-readback: --output ignored because --read-window=none")
    elif args.sr_output:
        print("sigrok-sr: --sr-output ignored because --read-window=none")

    trigger_info = write_trigger_window_outputs(
        raw_readback, status, args, raw_output_path,
        sample_offset=readback_offset // bytes_per_sample,
    ) if trigger_window_enabled else None
    product_summary = la_product_summary(
        "la-capture-raw-buffer",
        "direct-psram-raw-buffer",
        result_class,
        status,
        requested_target_bytes=requested_target_bytes,
        target_bytes=target_bytes,
        payload_bytes=payload_bytes,
        raw_output=raw_output_path,
        sr_output=sr_output_path,
        trigger_info=trigger_info,
        readback_safe=bool(readback_safe),
        validity=validity,
        extra={
            "readback_bytes": int(readback_bytes),
            "readback_offset": int(readback_offset),
            "total_dma_bytes": int(total_dma_bytes),
            "physical_overwritten": bool(physical_overwritten),
        },
    )

    result = {
        "mode": "direct-psram-raw-buffer",
        "product_summary": product_summary,
        "status": status,
        "validity": validity,
        "result_class": result_class,
        "readback_safe": bool(readback_safe),
        "readback_bytes": readback_bytes,
        "readback_offset": readback_offset,
        "raw_output": raw_output_path,
        "sr_output": sr_output_path,
        "requested_target_bytes": requested_target_bytes,
        "target_bytes": target_bytes,
        "trigger_info": trigger_info,
        "total_dma_bytes": total_dma_bytes,
        "physical_overwritten": bool(physical_overwritten),
        "hbview_artifacts": {
            "raw_output": raw_output_path,
            "sr_output": sr_output_path,
            "dsl_output": (
                os.path.splitext(sr_output_path)[0] + ".dsl"
                if sr_output_path and
                os.path.exists(os.path.splitext(sr_output_path)[0] + ".dsl")
                else ""
            ),
            "trigger_info": trigger_info,
        },
    }
    print_la_product_guidance(product_summary)
    write_capture_summary_json(args.summary_json, result)
    if start_error is not None:
        raise SystemExit(2)
    if not status.get("raw_mem_capture_done"):
        raise SystemExit(2)
    if no_data:
        raise SystemExit(2)
    return result


def la_validate_counter(args):
    kind = args.counter_kind
    if kind not in ("counter16", "gray16"):
        raise SystemExit("la-validate-counter supports --counter-kind counter16|gray16")

    sample_rate_hz = int(args.sample_rate_hz)
    if sample_rate_hz <= 0:
        raise SystemExit("--sample-rate must be positive")
    payload_bytes = int(args.payload_bytes)
    if payload_bytes <= 0:
        raise SystemExit("--payload-bytes must be positive")
    bytes_per_sample = 2
    requested_target = int(args.target_bytes)
    if requested_target <= 0:
        requested_target = int(args.seconds * sample_rate_hz * bytes_per_sample)
    guard = max(int(args.raw_stop_guard_bytes), int(args.rx_bytes), 64)
    safe_target = max(0, payload_bytes - guard)
    target_bytes = min(requested_target, safe_target if safe_target > 0 else payload_bytes)
    target_bytes &= ~63
    if target_bytes <= 0:
        raise SystemExit(
            f"target is empty: payload_bytes={payload_bytes} "
            f"guard={guard} requested_target={requested_target}"
        )

    timestamp = time.strftime("%Y%m%d_%H%M%S")
    label = f"{kind}_sample_{sample_rate_hz // 1000}k_{timestamp}"
    raw_path = waveform_output_path(args.output or f"capture/{label}.raw")
    sr_path = waveform_output_path(args.sr_output or os.path.splitext(raw_path)[0] + ".sr")
    summary_path = args.summary_json or os.path.splitext(raw_path)[0] + ".json"

    dev = find_device(INTERFACE_LA, claim=False, configure=False)
    result = None
    pattern_info = {}
    try:
        if not args.no_la_soft_cleanup:
            ctrl_la_reset(dev)
            time.sleep(max(0.0, args.la_soft_cleanup_settle_seconds))
        else:
            ctrl_la_hw_pattern_stop(dev)
        ctrl_la_hw_pattern_config(dev, 1, LA_HW_PATTERN_KINDS[kind])
        ctrl_la_hw_pattern_config(dev, 2, sample_rate_hz)
        ctrl_la_hw_pattern_start(dev, LA_HW_PATTERN_KINDS[kind])
        pattern_info = ctrl_la_hw_pattern_info(dev, args.timeout_ms)
        if not args.quiet:
            print("la-validate-counter-pattern:", pattern_info)
        time.sleep(max(0.0, args.pattern_settle_seconds))

        raw_args = argparse.Namespace(**vars(args))
        raw_args.trigger = args.trigger
        raw_args.read_window = "first"
        raw_args.read_all = True
        raw_args.output = raw_path
        raw_args.sr_output = sr_path
        raw_args.data_width = 16
        raw_args.raw_layout = "16x4"
        raw_args.rx_clock = "external"
        raw_args.rx_clk_gpio = args.rx_clk_gpio
        raw_args.rx_sample_edge = args.validate_rx_sample_edge
        raw_args.target_bytes = target_bytes
        raw_args.payload_bytes = payload_bytes
        raw_args.sample_rate_hz = sample_rate_hz
        result = la_capture_raw_buffer(raw_args)
    finally:
        ctrl_la_hw_pattern_stop(dev)

    if result is None:
        raise SystemExit(2)
    if not os.path.exists(raw_path):
        raise SystemExit(f"raw output missing: {raw_path}")

    with open(raw_path, "rb") as f:
        raw = f.read()
    validation = validate_counter_words(
        iter_16x4_group_major_words(raw),
        kind,
        discard_samples=max(0, int(args.discard_samples)),
        bit_mask=resolve_counter_mask(args),
        max_repeat=max(1, int(args.counter_max_repeat)),
    )
    status = result.get("status", {})
    status_ok = (
        int(status.get("raw_mem_capture_done") or 0) == 1 and
        int(status.get("rx_overflow") or 0) == 0 and
        int(status.get("raw_mem_edata_out_of_range_count") or 0) == 0 and
        int(status.get("raw_mem_buffer_overflow") or 0) == 0 and
        bool(result.get("readback_safe"))
    )
    trigger_ok = True
    if args.trigger == "gpio":
        trigger_ok = (
            int(status.get("gpio_trigger_count") or 0) > 0 and
            int(status.get("gpio_trigger_stop_requested") or 0) == 1 and
            int(status.get("gpio_trigger_stop_completed") or 0) == 1
        )
    ok = bool(validation["ok"] and status_ok and trigger_ok)
    dsl_path = os.path.splitext(sr_path)[0] + ".dsl"
    summary = {
        "command": "la-validate-counter",
        "kind": kind,
        "sample_rate_hz": sample_rate_hz,
        "counter_d0_frequency_hz": sample_rate_hz // 2,
        "payload_bytes": payload_bytes,
        "requested_target_bytes": requested_target,
        "target_bytes": target_bytes,
        "rx_clock": "external",
        "rx_clk_gpio": int(args.rx_clk_gpio),
        "rx_sample_edge": args.validate_rx_sample_edge,
        "raw_output": raw_path,
        "sr_output": sr_path,
        "dsl_output": dsl_path if os.path.exists(dsl_path) else "",
        "capture_result": result,
        "pattern_info": pattern_info,
        "validation": validation,
        "status_ok": status_ok,
        "trigger_ok": trigger_ok,
        "ok": ok,
    }
    write_capture_summary_json(summary_path, summary)
    print(
        "la-validate-counter-summary:",
        f"kind={kind}",
        f"sample_rate={sample_rate_hz}",
        f"counter_d0_hz={sample_rate_hz // 2}",
        f"mask=0x{int(validation.get('bit_mask', 0xffff)):04x}",
        f"low_contiguous={int(bool(validation.get('low_contiguous')))}",
        f"max_repeat={int(validation.get('max_repeat') or 1)}",
        f"target_bytes={target_bytes}",
        f"raw_bytes={len(raw)}",
        f"samples={validation['total_samples']}",
        f"checked={validation['checked_samples']}",
        f"bad={validation['bad_count']}",
        f"duplicates={validation['duplicate_count']}",
        f"jumps={validation['jump_count']}",
        f"gray_hamming_bad={validation['gray_hamming_bad_count']}",
        f"transition_mask=0x{validation['transition_mask']:04x}",
        f"missing_required=0x{validation['missing_required_transition_mask']:04x}",
        f"capture_done={status.get('raw_mem_capture_done')}",
        f"rx_overflow={status.get('rx_overflow')}",
        f"edata_oor={status.get('raw_mem_edata_out_of_range_count')}",
        f"readback_safe={int(bool(result.get('readback_safe')))}",
        f"trigger={args.trigger}",
        f"trigger_count={status.get('gpio_trigger_count')}",
        f"trigger_stop={status.get('gpio_trigger_stop_requested')}/"
        f"{status.get('gpio_trigger_stop_completed')}",
        f"ok={int(ok)}",
    )
    print(
        "la-validate-counter-files:",
        f"raw={raw_path}",
        f"sr={sr_path}",
        f"dsl={dsl_path if os.path.exists(dsl_path) else ''}",
        f"summary={summary_path}",
    )
    if not ok:
        if validation["errors"]:
            print("la-validate-counter-first-errors:", validation["errors"])
        raise SystemExit(2)
    return summary


def la_capture_auto(args):
    command_name = getattr(args, "direction", "la-capture-auto") or "la-capture-auto"
    product_storage_bytes = la_product_storage_bytes(args)
    product_policy_args = argparse.Namespace(**vars(args))
    product_pair_policy = apply_prle_product_pair_policy(
        product_policy_args, product_policy_args.active_channels)
    capture_config = la_capture_config_summary(product_policy_args, product_pair_policy)
    if not getattr(args, "no_la_soft_cleanup", False):
        dev = find_device(INTERFACE_LA, claim=False, configure=False)
        try:
            ctrl_la_reset(dev)
        finally:
            usb.util.dispose_resources(dev)
        time.sleep(max(0.0, float(getattr(args, "la_soft_cleanup_settle_seconds", 0.05))))
    probe_status = {
        "preflight_probe_skipped": 1,
        "runtime_mix_entropy_enabled": 1,
        "sample_rate_hz": int(product_policy_args.sample_rate_hz),
        "target_bytes": 0,
        "frame_count": 0,
        "rle_frame_count": 0,
        "raw_frame_count": 0,
        "compression_ratio_x1000": 0,
        "pair_policy_raw_mask": product_pair_policy["raw_mask"],
        "pair_policy_mix_mask": product_pair_policy["mix_mask"],
        "last_entropy_raw_mask": 0,
        "last_user_raw_mask": product_pair_policy["raw_mask"],
        "raw_overflow": 0,
        "encode_overflow": 0,
        "psram_overflow": 0,
    }
    high_entropy = False
    reason = "preflight-entropy-probe-skipped"
    runtime_prle_reason = "product-prle-runtime-mix"
    print(
        "preflight-entropy-probe:",
        f"skipped=1",
        f"decision_reason={reason}",
        f"runtime_mix_entropy_enabled=1",
        f"product_policy_reason={product_pair_policy['reason']}",
        f"mix_default_allowed={product_pair_policy['mix_default_allowed']}",
        f"channel_rate={product_pair_policy['channel_rate']}",
        f"mix_safe_channel_rate={product_pair_policy['safe_channel_rate']}",
        f"mix_safe_max_sample_rate={product_pair_policy['safe_max_sample_rate_hz']}",
        ("pair_policy=pending-device-resolve" if prle_channel_policy_requested(product_policy_args) else
         f"pair_policy={prle_pair_policy_text(product_pair_policy['raw_mask'], product_pair_policy['active_channels'])}"),
        f"enabled_channel_mask=0x{int(product_pair_policy.get('enabled_channel_mask') or 0):04x}",
        f"raw_channel_mask=0x{int(product_pair_policy.get('raw_channel_mask') or 0):04x}",
        f"sample_rate={hz3(probe_status.get('sample_rate_hz'))}",
        f"target={probe_status.get('target_bytes')}",
        f"frames={probe_status.get('frame_count')}",
        f"rle_frames={probe_status.get('rle_frame_count')}",
        f"raw_frames={probe_status.get('raw_frame_count')}",
        f"ratio_x1000={probe_status.get('compression_ratio_x1000')}",
        f"policy_raw_mask=0x{int(probe_status.get('pair_policy_raw_mask') or 0):02x}",
        f"policy_mix_mask=0x{int(probe_status.get('pair_policy_mix_mask') or 0):02x}",
        f"last_entropy_raw=0x{int(probe_status.get('last_entropy_raw_mask') or 0):02x}",
        f"last_user_raw=0x{int(probe_status.get('last_user_raw_mask') or 0):02x}",
        f"raw_overflow={probe_status.get('raw_overflow')}",
        f"encode_overflow={probe_status.get('encode_overflow')}",
        f"psram_overflow={probe_status.get('psram_overflow')}",
    )
    # Product capture stays on PRLE raw/mix. Direct raw-buffer remains available
    # as an explicit diagnostic command, but the governor must not bypass PRLE.
    use_direct_raw_buffer = False
    if use_direct_raw_buffer:
        raw_args = argparse.Namespace(**vars(args))
        if int(raw_args.rx_bytes) == 4096:
            raw_args.rx_bytes = LA_RAW_PRODUCT_RX_BYTES
        if raw_args.read_window == "none" and (
                raw_args.read_all or raw_args.output or raw_args.sr_output):
            raw_args.read_window = "first"
        if (raw_args.output or raw_args.sr_output) and not raw_args.read_all:
            raw_args.read_all = True
        raw_data_width, _, _ = raw_mem_format_from_args(raw_args, 16, "16x4")
        raw_bytes_per_sample = (raw_data_width + 7) // 8
        requested_target = int(raw_args.target_bytes)
        if requested_target <= 0:
            requested_target = int(raw_args.seconds * raw_args.sample_rate_hz *
                                   raw_bytes_per_sample)
        requested_target &= ~63
        raw_payload_bytes = int(raw_args.payload_bytes)
        raw_stop_guard_bytes = max(
            int(getattr(raw_args, "raw_stop_guard_bytes",
                        LA_RAW_DIRECT_STOP_GUARD_BYTES)),
            int(raw_args.rx_bytes),
            64,
        )
        raw_safe_target_bytes = max(0, raw_payload_bytes - raw_stop_guard_bytes) & ~63
        raw_psram_full_overflow = 0
        if raw_safe_target_bytes <= 0:
            raise SystemExit(
                "high-entropy raw-buffer payload is too small for the configured stop guard: "
                f"payload_bytes={raw_payload_bytes} guard_bytes={raw_stop_guard_bytes}"
            )
        if requested_target > raw_safe_target_bytes:
            raw_args.target_bytes = raw_safe_target_bytes
            raw_psram_full_overflow = 1
        elif requested_target > 0:
            raw_args.target_bytes = requested_target
        print(
            "runtime-prle-decision:",
            "mode=direct-psram-raw-buffer",
            "reason=high-entropy-or-probe-pressure",
            f"read_window={raw_args.read_window}",
            f"read_all={int(raw_args.read_all)}",
            f"requested_target_bytes={requested_target}",
            f"target_bytes={raw_args.target_bytes}",
            f"payload_bytes={raw_payload_bytes}",
            f"rx_bytes={raw_args.rx_bytes}",
            f"stop_guard_bytes={raw_stop_guard_bytes}",
            f"psram_full_overflow={raw_psram_full_overflow}",
        )
        result = la_capture_raw_buffer(raw_args)
        result_class = result.get("result_class") if result else LA_RESULT_CAPTURE_OVERFLOW
        if raw_psram_full_overflow and result_class == LA_RESULT_BOUNDED_COMPLETE:
            result_class = LA_RESULT_BOUNDED_FULL
        print(
            "capture-governor-result:",
            f"class={result_class}",
            "selected_mode=direct-psram-raw-buffer",
            f"decision_reason={reason}",
            f"requested_target_bytes={requested_target}",
            f"target_bytes={int(raw_args.target_bytes)}",
            f"payload_bytes={raw_payload_bytes}",
            f"psram_full_overflow={raw_psram_full_overflow}",
            f"readback_safe={int(bool(result.get('readback_safe')) if result else 0)}",
        )
        product_summary = la_product_summary(
            command_name,
            "direct-psram-raw-buffer",
            result_class,
            result.get("status") if result else {},
            requested_target_bytes=requested_target,
            target_bytes=int(raw_args.target_bytes),
            payload_bytes=raw_payload_bytes,
            raw_output=result.get("raw_output") if result else "",
            sr_output=result.get("sr_output") if result else "",
            trigger_info=result.get("trigger_info") if result else None,
            decision_reason=reason,
            high_entropy=True,
            readback_safe=bool(result.get("readback_safe")) if result else False,
            validity=result.get("validity") if result else "",
            capture_config=capture_config,
            extra={
                "psram_full_overflow": bool(raw_psram_full_overflow),
                "stop_guard_bytes": raw_stop_guard_bytes,
                "product_storage_bytes": product_storage_bytes,
                "raw_payload_bytes": raw_payload_bytes,
                "probe_status": probe_status,
            },
        )
        summary = {
            **product_summary,
            "command": command_name,
            "selected_mode": "direct-psram-raw-buffer",
            "result_class": result_class,
            "high_entropy": True,
            "decision_reason": reason,
            "probe_status": probe_status,
            "capture_status": result.get("status") if result else None,
            "requested_target_bytes": requested_target,
            "target_bytes": int(raw_args.target_bytes),
            "payload_bytes": raw_payload_bytes,
            "stop_guard_bytes": raw_stop_guard_bytes,
            "psram_full_overflow": bool(raw_psram_full_overflow),
            "validity": result.get("validity") if result else "",
            "readback_safe": bool(result.get("readback_safe")) if result else False,
            "readback_bytes": int(result.get("readback_bytes") or 0) if result else 0,
            "readback_offset": int(result.get("readback_offset") or 0) if result else 0,
            "raw_output": result.get("raw_output") if result else "",
            "sr_output": result.get("sr_output") if result else "",
            "trigger_info": result.get("trigger_info") if result else None,
            "product_summary": product_summary,
            "recommended_action": product_summary.get("recommended_action"),
        }
        print_la_product_guidance(product_summary)
        write_capture_summary_json(args.summary_json, summary)
        return result

    prle_args = argparse.Namespace(**vars(product_policy_args))
    prle_args.mode = "direct-internal-block"
    prle_args.stream_usb = True
    prle_args.prle_async_stream = True
    if int(prle_args.stream_chunk_size) == LA_PRLE_DEFAULT_STREAM_CHUNK_SIZE:
        prle_args.stream_chunk_size = LA_PRLE_PRODUCT_ASYNC_STREAM_CHUNK_SIZE
    if int(prle_args.async_depth) <= 0:
        prle_args.async_depth = LA_PRLE_PRODUCT_ASYNC_DEPTH
    prle_args.prle_force_rle = False
    prle_args.product_start = True
    prle_args.payload_bytes = LA_PRLE_ZC_PAYLOAD_BYTES
    prle_args.psram_buffer_bytes = max(int(prle_args.psram_buffer_bytes),
                                       product_storage_bytes)
    if prle_args.target_bytes <= 0:
        prle_args.target_bytes = int(prle_args.seconds * prle_args.sample_rate_hz * 2)
    if prle_args.output and not prle_args.prle_output:
        prle_args.prle_output = prle_args.output
    print(
        "runtime-prle-decision:",
        "mode=block-worker-prle-usb-stream",
        f"reason={runtime_prle_reason}",
        "runtime_mix_entropy_enabled=1",
        f"stream_ep_count={prle_args.stream_ep_count}",
        f"async_stream={int(prle_args.prle_async_stream)}",
        f"async_depth={int(prle_args.async_depth)}",
        f"stream_chunk_size={int(prle_args.stream_chunk_size)}",
        f"target_bytes={prle_args.target_bytes}",
        ("pair_policy=pending-device-resolve" if prle_channel_policy_requested(prle_args) else
         f"pair_policy={prle_pair_policy_text(product_pair_policy['raw_mask'], product_pair_policy['active_channels'])}"),
        f"enabled_channel_mask=0x{int(product_pair_policy.get('enabled_channel_mask') or 0):04x}",
        f"raw_channel_mask=0x{int(product_pair_policy.get('raw_channel_mask') or 0):04x}",
        f"policy_reason={product_pair_policy['reason']}",
        f"prle_output={prle_args.prle_output or ''}",
        f"sr_output={prle_args.sr_output or ''}",
    )
    status = la_parlio_rle_psram_bench(prle_args)
    result_class = la_prle_stream_result_class(status)
    child_product_summary = status.get("product_summary") or {}
    child_artifacts = child_product_summary.get("artifacts") or {}
    actual_prle_output = child_artifacts.get("prle_output") or prle_args.prle_output or ""
    actual_sr_output = child_artifacts.get("sr_output") or prle_args.sr_output or ""
    actual_trigger_info = status.get("host_trigger_info") if status else None
    print(
        "capture-governor-result:",
        f"class={result_class}",
        "selected_mode=block-worker-prle-usb-stream",
        f"decision_reason={runtime_prle_reason}",
        f"target_bytes={int(status.get('target_bytes') or prle_args.target_bytes)}",
        f"frames={status.get('frame_count')}",
        f"rle_frames={status.get('rle_frame_count')}",
        f"raw_frames={status.get('raw_frame_count')}",
        f"psram_full_stop={status.get('psram_full_stop_requested')}",
    )
    product_summary = la_product_summary(
        command_name,
        "block-worker-prle-usb-stream",
        result_class,
        status,
        requested_target_bytes=int(prle_args.target_bytes),
        target_bytes=int(status.get("target_bytes") or prle_args.target_bytes),
        payload_bytes=int(prle_args.payload_bytes),
        psram_bytes=int(prle_args.psram_buffer_bytes),
        sr_output=actual_sr_output,
        prle_output=actual_prle_output,
        trigger_info=actual_trigger_info,
        decision_reason=reason,
        high_entropy=high_entropy,
        readback_safe=True,
        validity="prle-stream",
        capture_config=la_capture_config_summary(prle_args, product_pair_policy),
        extra={
            "product_storage_bytes": product_storage_bytes,
            "probe_status": probe_status,
            "preflight_entropy_probe_skipped": True,
            "runtime_mix_entropy_enabled": True,
            "product_pair_policy": product_pair_policy,
        },
    )
    summary = {
        **product_summary,
        "command": command_name,
        "selected_mode": "block-worker-prle-usb-stream",
        "result_class": result_class,
        "high_entropy": high_entropy,
        "decision_reason": runtime_prle_reason,
        "preflight_entropy_probe_skipped": True,
        "runtime_mix_entropy_enabled": True,
        "probe_status": probe_status,
        "capture_status": status,
        "requested_target_bytes": int(prle_args.target_bytes),
        "target_bytes": int(status.get("target_bytes") or prle_args.target_bytes),
        "psram_full_overflow": bool(int(status.get("psram_full_stop_requested") or 0)),
        "prle_output": actual_prle_output,
        "sr_output": actual_sr_output,
        "trigger_info": actual_trigger_info,
        "product_pair_policy": product_pair_policy,
        "hbview_artifacts": {
            "prle_output": actual_prle_output,
            "sr_output": actual_sr_output,
            "dsl_output": la_existing_dsl_path(actual_sr_output),
            "trigger_info": actual_trigger_info,
        },
        "recommended_action": product_summary.get("recommended_action"),
    }
    print_la_product_guidance(summary)
    write_capture_summary_json(args.summary_json, summary)
    return status


def la_hbview_capture(args):
    stamp = time.strftime("%Y%m%d_%H%M%S")
    name = args.capture_name or f"hbview_la_{int(args.sample_rate_hz) // 1000}k_{stamp}"
    out_dir = args.hbview_output_dir or "capture"
    os.makedirs(out_dir, exist_ok=True)
    base = os.path.join(out_dir, name)

    hb_args = argparse.Namespace(**vars(args))
    hb_args.direction = "la-hbview-capture"
    hb_args.summary_json = hb_args.summary_json or f"{base}.json"
    hb_args.output = hb_args.output or f"{base}.raw"
    hb_args.prle_output = hb_args.prle_output or f"{base}.prle"
    hb_args.sr_output = hb_args.sr_output or f"{base}.sr"
    hb_args.read_window = "first"
    hb_args.read_all = True

    print(
        "hbview-capture-start:",
        f"name={name}",
        f"summary={hb_args.summary_json}",
        f"raw={hb_args.output}",
        f"prle={hb_args.prle_output}",
        f"sr={hb_args.sr_output}",
        f"trigger={hb_args.trigger}",
        f"trigger_channel={hb_args.trigger_channel}",
    )
    result = la_capture_auto(hb_args)
    summary = {}
    if hb_args.summary_json and os.path.exists(hb_args.summary_json):
        with open(hb_args.summary_json, "r", encoding="utf-8") as f:
            summary = json.load(f)
    product = summary.get("product_summary") or summary
    artifacts = product.get("artifacts", {})
    print(
        "hbview-capture-result:",
        f"class={product.get('result_class')}",
        f"mode={product.get('selected_mode')}",
        f"overflow={product.get('overflow_class')}",
        f"action={product.get('recommended_action')}",
        f"summary={hb_args.summary_json}",
        f"sr={artifacts.get('sr_output', '')}",
        f"dsl={artifacts.get('dsl_output', '')}",
        f"trigger_sr={artifacts.get('trigger_sr_output', '')}",
        f"trigger_dsl={artifacts.get('trigger_dsl_output', '')}",
    )
    print_la_product_guidance(product)
    return result


def la_trigger_matrix_selftest(args):
    sample_count = 64
    edge_sample = 17
    entries = []

    def check_words(source_name, words, channel, edge, expected):
        found, selection = select_trigger_edge_sample(
            words, channel, edge, 0, args.pre_samples,
            args.trigger_search_margin_samples)
        ok = found == expected
        entries.append({
            "source": source_name,
            "channel": channel,
            "edge": edge,
            "expected": expected,
            "found": found,
            "ok": ok,
            "selected_by": selection.get("selected_by"),
        })
        return ok

    ok = True
    for channel in range(16):
        mask = 1 << channel
        rising_words = [0 if i < edge_sample else mask
                        for i in range(sample_count)]
        falling_words = [mask if i < edge_sample else 0
                         for i in range(sample_count)]

        raw_rising = list(iter_16x4_group_major_words(
            pack_16x4_words_to_group_major(rising_words)))
        raw_falling = list(iter_16x4_group_major_words(
            pack_16x4_words_to_group_major(falling_words)))

        for source_name, rise, fall in (
                ("raw-16x4-group-major", raw_rising, raw_falling),
                ("prle-decoded-logic", rising_words, falling_words)):
            ok &= check_words(source_name, rise, channel, "rising", edge_sample)
            ok &= check_words(source_name, rise, channel, "either", edge_sample)
            ok &= check_words(source_name, fall, channel, "falling", edge_sample)
            ok &= check_words(source_name, fall, channel, "either", edge_sample)

    passed = sum(1 for item in entries if item["ok"])
    result = {
        "command": "la-trigger-matrix-selftest",
        "sample_count": sample_count,
        "edge_sample": edge_sample,
        "entry_count": len(entries),
        "passed": passed,
        "failed": len(entries) - passed,
        "ok": ok,
        "entries": entries,
    }
    write_capture_summary_json(args.summary_json, result)
    print(
        "la-trigger-matrix-selftest:",
        f"ok={int(ok)}",
        f"passed={passed}/{len(entries)}",
        "sources=raw-16x4-group-major,prle-decoded-logic",
        "channels=0..15",
        "edges=rising,falling,either",
    )
    if not ok:
        print("la-trigger-matrix-failures:",
              [item for item in entries if not item["ok"]][:8])
        raise SystemExit(2)
    return result


def la_bench_gpio_trigger(args):
    if args.mode not in ("idle", "capture"):
        raise SystemExit("la-bench-gpio-trigger requires --mode idle or capture")
    dev = find_device(INTERFACE_LA, claim=False, configure=False)
    post_bytes = max(0, int(args.post_samples)) * 2
    ctrl_la_gpio_trigger_set_post_bytes(dev, post_bytes)

    start_error = None
    try:
        if args.mode == "capture":
            ctrl_la_raw_mem_set_target(dev, args.target_bytes or 0, True)
            ctrl_la_raw_mem_set_rx_bytes(dev, args.rx_bytes)
            ctrl_la_raw_mem_set_direct_buffer(dev, args.payload_bytes)
            ctrl_la_raw_mem_set_setup_only(dev, False)
            ctrl_la_raw_mem_start(dev, "direct-psram-dma", args.sample_rate_hz,
                                  args.timeout_ms)
        ctrl_la_gpio_trigger_start(
            dev, args.mode, args.trigger_channel, args.edge,
            trigger_gpio=args.trigger_gpio,
            debug_toggle_gpio=args.debug_toggle_gpio,
        )
    except usb.core.USBError as exc:
        start_error = exc

    deadline = time.monotonic() + args.seconds
    status = ctrl_la_status(dev)
    if not args.quiet:
        print("la-bench-gpio-trigger-start:", status)
    while time.monotonic() < deadline:
        status = ctrl_la_status(dev)
        if args.mode == "idle" and status.get("gpio_trigger_count", 0) > 0:
            break
        if args.mode == "capture" and status.get("raw_mem_capture_done"):
            break
        time.sleep(0.01)

    if args.mode == "capture":
        status = ctrl_la_status(dev)
        if not status.get("raw_mem_capture_done") and status.get("active"):
            ctrl_la_raw_mem_stop(dev)
            time.sleep(0.02)

    ctrl_la_gpio_trigger_stop(dev)
    status = ctrl_la_status(dev)
    if start_error is not None:
        print(f"la-bench-gpio-trigger-start-error: {start_error}")
    print("la-bench-gpio-trigger-stop:", status)
    print(
        f"mode={args.mode} edge={args.edge} channel={args.trigger_channel} "
        f"trigger_gpio={status.get('gpio_trigger_gpio')} "
        f"same_pad={status.get('gpio_trigger_same_pad')} "
        f"debug_gpio={status.get('gpio_trigger_debug_toggle_gpio')} "
        f"count={status.get('gpio_trigger_count')} "
        f"enabled={status.get('gpio_trigger_enabled')} "
        f"oneshot_disabled={status.get('gpio_trigger_oneshot_disabled')} "
        f"arm_us={status.get('gpio_trigger_arm_us')} "
        f"isr_us={status.get('gpio_trigger_isr_us')} "
        f"task_us={status.get('gpio_trigger_task_us')} "
        f"lat_arm_to_isr_us={status.get('gpio_trigger_latency_arm_to_isr_us')} "
        f"lat_isr_to_task_us={status.get('gpio_trigger_latency_isr_to_task_us')} "
        f"bytes_snapshot={status.get('gpio_trigger_bytes_snapshot')} "
        f"wrap_snapshot={status.get('gpio_trigger_descriptor_wrap_snapshot')} "
        f"task_notified={status.get('gpio_trigger_task_notified')} "
        f"stop_requested={status.get('gpio_trigger_stop_requested')} "
        f"stop_completed={status.get('gpio_trigger_stop_completed')} "
        f"stop_request_us={status.get('gpio_trigger_stop_request_us')} "
        f"stop_done_us={status.get('gpio_trigger_stop_done_us')} "
        f"error=0x{status.get('gpio_trigger_error', 0):08x}"
    )
    if args.mode == "capture":
        print(
            f"capture sample_rate={status.get('sample_rate_hz')} "
            f"observed={status.get('raw_mem_bytes_observed')} "
            f"callback_window={rate3(status.get('raw_mem_callback_window_bytes_per_sec'))} "
            f"rx_overflow={status.get('rx_overflow')} "
            f"edata_oor={status.get('raw_mem_edata_out_of_range_count')} "
            f"wraps={status.get('raw_mem_descriptor_wrap_count')} "
            f"payload_size={status.get('raw_mem_payload_size')} "
            f"done={status.get('raw_mem_capture_done')}"
        )


def ctrl_set_swd_delay(dev, selector, delay):
    dev.ctrl_transfer(CTRL_OUT, REQ_SET_SWD_DELAY, selector, delay, None)


def ctrl_swd_delay(dev):
    raw = bytes(dev.ctrl_transfer(CTRL_IN, REQ_GET_SWD_DELAY, 0, 0, struct.calcsize(SWD_DELAY_FMT)))
    values = struct.unpack(SWD_DELAY_FMT, raw)
    if values[0] != SWD_DELAY_MAGIC:
        raise RuntimeError("bad SWD delay magic")
    keys = (
        "magic", "nominal_delay", "line_delay", "write_delay", "read_delay",
        "cycle_delay", "requested_hz", "auto_line_delay", "auto_write_delay",
        "auto_read_delay", "auto_cycle_delay", "effective_line_delay",
        "effective_write_delay", "effective_read_delay", "effective_cycle_delay",
        "fast_clock",
    )
    return dict(zip(keys, values))


def dap_vendor_boot_rom(dev, timeout_ms):
    packet = bytes([DAP_VENDOR_BOOT_ROM, DAP_VENDOR_BOOT_ROM_KEY])
    dev.write(EP_OUT, packet, timeout=timeout_ms)
    response = bytes(dev.read(EP_IN, 64, timeout=timeout_ms))
    if len(response) < 3 or response[0] != DAP_VENDOR_BOOT_ROM or response[1] != 0:
        raise RuntimeError(f"boot-rom vendor command failed: {response.hex()}")
    print("boot-rom command accepted; device should re-enumerate as ESP32-P4 ROM loader")


DAP_PACKET_SIZE = 2048


def dap_command(dev, packet, timeout_ms, read_size=512):
    dev.write(EP_OUT, bytes(packet), timeout=timeout_ms)
    return bytes(dev.read(EP_IN, read_size, timeout=timeout_ms))


def dap_drain_in(dev, max_packets=16):
    drained = 0
    for _ in range(max_packets):
        try:
            dev.read(EP_IN, 2048, timeout=5)
            drained += 1
        except usb.core.USBError:
            break
    return drained


def dap_expect_status(dev, cmd, packet, timeout_ms):
    response = dap_command(dev, packet, timeout_ms)
    if len(response) < 2 or response[0] != cmd or response[1] != DAP_OK:
        raise RuntimeError(f"DAP command 0x{cmd:02x} failed: {response.hex()}")
    return response


def dap_swj_sequence(dev, bits, bit_count, timeout_ms):
    dap_expect_status(dev, DAP_SWJ_SEQUENCE,
                      [DAP_SWJ_SEQUENCE, bit_count & 0xFF] + list(bits),
                      timeout_ms)


def dap_swj_switch_to_swd(dev, timeout_ms):
    dap_swj_sequence(dev, b"\xff" * 8, 64, timeout_ms)
    dap_swj_sequence(dev, b"\x9e\xe7", 16, timeout_ms)
    dap_swj_sequence(dev, b"\xff" * 8, 64, timeout_ms)
    dap_swj_sequence(dev, b"\x00", 8, timeout_ms)


def dap_trace_status_command(dev, cmd, timeout_ms):
    return dap_expect_status(dev, cmd, [cmd], timeout_ms)


def dap_trace_clear(dev, timeout_ms):
    dap_trace_status_command(dev, DAP_VENDOR_TRACE_CLEAR, timeout_ms)


def dap_trace_enable_idcode_once(dev, timeout_ms):
    dap_trace_status_command(dev, DAP_VENDOR_TRACE_ENABLE_IDCODE_ONCE, timeout_ms)


def dap_trace_disable(dev, timeout_ms):
    dap_trace_status_command(dev, DAP_VENDOR_TRACE_DISABLE, timeout_ms)


def dap_trace_info(dev, timeout_ms):
    response = dap_command(dev, [DAP_VENDOR_TRACE_GET_INFO], timeout_ms)
    size = struct.calcsize(TRACE_INFO_FMT)
    if len(response) < 1 + size or response[0] != DAP_VENDOR_TRACE_GET_INFO:
        raise RuntimeError(f"trace info failed: {response.hex()}")
    values = struct.unpack_from(TRACE_INFO_FMT, response, 1)
    keys = (
        "timer_freq_hz", "buffer_size", "write_index", "overflow_count",
        "enabled", "armed_once", "record_size", "captured",
    )
    return dict(zip(keys, values))


def dap_trace_read(dev, offset, length, timeout_ms):
    packet = bytearray([DAP_VENDOR_TRACE_READ])
    packet += struct.pack("<II", offset, length)
    response = dap_command(dev, packet, timeout_ms)
    if len(response) < 2 or response[0] != DAP_VENDOR_TRACE_READ:
        raise RuntimeError(f"trace read failed: {response.hex()}")
    got = response[1]
    if len(response) < 2 + got:
        raise RuntimeError(f"short trace read: got header {response.hex()}")
    return response[2:2 + got]


def dap_swd_init(dev, clock_hz, timeout_ms):
    dap_drain_in(dev)
    response = dap_command(dev, [DAP_CONNECT, DAP_PORT_SWD], timeout_ms)
    if len(response) < 2 or response[0] != DAP_CONNECT or response[1] != DAP_PORT_SWD:
        raise RuntimeError(f"DAP_Connect SWD failed: {response.hex()}")

    dap_expect_status(dev, DAP_SWJ_CLOCK,
                      [DAP_SWJ_CLOCK] + list(struct.pack("<I", clock_hz)),
                      timeout_ms)
    dap_swj_switch_to_swd(dev, timeout_ms)
    dap_expect_status(dev, DAP_SWD_CONFIGURE, [DAP_SWD_CONFIGURE, 0x00], timeout_ms)
    dap_expect_status(dev, DAP_TRANSFER_CONFIGURE,
                      [DAP_TRANSFER_CONFIGURE, 0x00, 0x40, 0x00, 0x00, 0x00],
                      timeout_ms)


def dap_swd_read_dp_idcode(dev, timeout_ms):
    request = DAP_TRANSFER_RNW
    response = dap_command(dev, [DAP_TRANSFER, 0x00, 0x01, request], timeout_ms)
    if len(response) < 3 or response[0] != DAP_TRANSFER:
        raise RuntimeError(f"DAP_Transfer IDCODE failed: {response.hex()}")
    transfer_count = response[1]
    ack = response[2]
    data = struct.unpack_from("<I", response, 3)[0] if len(response) >= 7 else None
    return {
        "transfer_count": transfer_count,
        "ack": ack,
        "data": data,
        "raw": response,
    }


def dap_swd_bench_single_transfer(dev, swd_request, write_data, iterations, timeout_ms,
                                  command=DAP_VENDOR_SWD_BENCH_SINGLE_TRANSFER):
    packet = bytearray([command])
    packet += struct.pack("<III", swd_request, write_data, iterations)
    response = dap_command(dev, packet, timeout_ms)
    size = struct.calcsize(SWD_BENCH_FMT)
    if len(response) < 1 + size or response[0] != command:
        raise RuntimeError(f"SWD bench command failed: {response.hex()}")
    values = struct.unpack_from(SWD_BENCH_FMT, response, 1)
    keys = (
        "magic", "version", "status", "request", "write_data", "iterations",
        "timer_freq_hz", "io_mode", "dedicated_enabled", "fast_clock",
        "turnaround", "idle_cycles", "ok_count", "wait_count", "fault_count",
        "error_count", "protocol_count", "last_ack", "last_data",
        "min_cycles", "max_cycles", "total_cycles",
        "request_min_cycles", "request_max_cycles", "request_total_cycles",
        "ack_min_cycles", "ack_max_cycles", "ack_total_cycles",
        "data_min_cycles", "data_max_cycles", "data_total_cycles",
        "overhead_min_cycles", "overhead_max_cycles", "overhead_total_cycles",
    )
    result = dict(zip(keys, values))
    if result["magic"] != SWD_BENCH_MAGIC:
        raise RuntimeError(f"bad SWD bench magic: 0x{result['magic']:08x}")
    return result


def cycles_to_ns(cycles, freq_hz):
    return (cycles * 1_000_000_000) / freq_hz if freq_hz else 0.0


def swd_bench_average(result, total_key):
    iterations = result["iterations"] or 1
    return result[total_key] / iterations


def print_swd_bench(result):
    freq = result["timer_freq_hz"]
    iterations = result["iterations"] or 1
    print(
        f"request=0x{result['request']:02x} iterations={iterations} "
        f"status=0x{result['status']:08x} timer={freq}Hz"
    )
    print(
        f"ack ok/wait/fault/error/protocol="
        f"{result['ok_count']}/{result['wait_count']}/{result['fault_count']}/"
        f"{result['error_count']}/{result['protocol_count']} "
        f"last_ack=0x{result['last_ack']:02x} last_data=0x{result['last_data']:08x}"
    )
    print(
        f"io_mode={result['io_mode']} dedicated={result['dedicated_enabled']} "
        f"fast_clock={result['fast_clock']} turnaround={result['turnaround']} idle={result['idle_cycles']}"
    )

    rows = (
        ("total", "total_cycles", "min_cycles", "max_cycles"),
        ("request", "request_total_cycles", "request_min_cycles", "request_max_cycles"),
        ("turnaround_ack", "ack_total_cycles", "ack_min_cycles", "ack_max_cycles"),
        ("data_parity_turnaround", "data_total_cycles", "data_min_cycles", "data_max_cycles"),
        ("measure_overhead", "overhead_total_cycles", "overhead_min_cycles", "overhead_max_cycles"),
    )
    print("phase,avg_cycles,min_cycles,max_cycles,avg_ns,min_ns,max_ns")
    for name, total_key, min_key, max_key in rows:
        avg_cycles = swd_bench_average(result, total_key)
        min_cycles = result[min_key]
        max_cycles = result[max_key]
        print(
            f"{name},{avg_cycles:.3f},{min_cycles},{max_cycles},"
            f"{cycles_to_ns(avg_cycles, freq):.1f},"
            f"{cycles_to_ns(min_cycles, freq):.1f},"
            f"{cycles_to_ns(max_cycles, freq):.1f}"
        )


def dap_swd_mem_bench(dev, mode, address, words, seed, timeout_ms):
    packet = bytearray([DAP_VENDOR_SWD_MEM_BENCH])
    packet += struct.pack("<IIII", mode, address, words, seed)
    response = dap_command(dev, packet, timeout_ms, read_size=DAP_PACKET_SIZE)
    size = struct.calcsize(SWD_MEM_BENCH_FMT)
    if len(response) < 1 + size or response[0] != DAP_VENDOR_SWD_MEM_BENCH:
        raise RuntimeError(f"SWD memory bench command failed: {response.hex()}")
    values = struct.unpack_from(SWD_MEM_BENCH_FMT, response, 1)
    keys = (
        "magic", "version", "status", "mode", "address", "words",
        "pattern_seed", "timer_freq_hz", "io_mode", "dedicated_enabled",
        "fast_clock", "write_us", "read_us", "verify_errors",
        "first_mismatch_index", "expected", "actual", "ok_count",
        "wait_count", "fault_count", "error_count", "protocol_count",
        "last_ack", "last_data", "ctrl_stat",
    )
    result = dict(zip(keys, values))
    if result["magic"] != SWD_MEM_BENCH_MAGIC:
        raise RuntimeError(f"bad SWD memory bench magic: 0x{result['magic']:08x}")
    return result


def swd_mem_pattern_words(words, seed):
    return [
        (seed ^ 0xA5A50000 ^ ((i * 0x9E3779B9) & 0xFFFFFFFF) ^ ((i << 16) & 0xFFFFFFFF)) & 0xFFFFFFFF
        for i in range(words)
    ]


def dap_swd_mem_block(dev, mode, address, words, payload, timeout_ms):
    packet = bytearray([DAP_VENDOR_SWD_MEM_BLOCK])
    packet += struct.pack("<III", mode, address, words)
    if mode == SWD_MEM_BENCH_MODES["write"]:
        if len(payload) != words * 4:
            raise RuntimeError(f"write payload length {len(payload)} does not match words={words}")
        packet += payload
    size = struct.calcsize(SWD_MEM_BENCH_FMT)
    read_size = 1 + size
    if mode == SWD_MEM_BENCH_MODES["read"]:
        read_size += words * 4
    response = dap_command(dev, packet, timeout_ms, read_size=read_size)
    if len(response) < 1 + size or response[0] != DAP_VENDOR_SWD_MEM_BLOCK:
        raise RuntimeError(f"SWD memory block command failed: {response.hex()}")
    values = struct.unpack_from(SWD_MEM_BENCH_FMT, response, 1)
    keys = (
        "magic", "version", "status", "mode", "address", "words",
        "pattern_seed", "timer_freq_hz", "io_mode", "dedicated_enabled",
        "fast_clock", "write_us", "read_us", "verify_errors",
        "first_mismatch_index", "expected", "actual", "ok_count",
        "wait_count", "fault_count", "error_count", "protocol_count",
        "last_ack", "last_data", "ctrl_stat",
    )
    result = dict(zip(keys, values))
    if result["magic"] != SWD_MEM_BENCH_MAGIC:
        raise RuntimeError(f"bad SWD memory block magic: 0x{result['magic']:08x}")
    data = response[1 + size:]
    return result, data


def dap_swd_mem_raw_block(dev, mode, address, words, payload, timeout_ms):
    packet = bytearray([DAP_VENDOR_SWD_MEM_RAW_BLOCK, mode & 0xFF, 0, 0])
    packet += struct.pack("<II", address, words)
    if mode == SWD_MEM_BENCH_MODES["write"]:
        if len(payload) != words * 4:
            raise RuntimeError(f"write payload length {len(payload)} does not match words={words}")
        packet += payload
    size = struct.calcsize(SWD_MEM_BENCH_FMT)
    read_size = 1 + size
    if mode == SWD_MEM_BENCH_MODES["read"]:
        read_size += words * 4
    dev.write(EP_OUT, bytes(packet), timeout=timeout_ms)
    response = bytes(dev.read(EP_IN, read_size, timeout=timeout_ms))
    if len(response) < 1 + size or response[0] != DAP_VENDOR_SWD_MEM_RAW_BLOCK:
        raise RuntimeError(f"SWD memory raw block command failed: {response.hex()}")
    values = struct.unpack_from(SWD_MEM_BENCH_FMT, response, 1)
    keys = (
        "magic", "version", "status", "mode", "address", "words",
        "pattern_seed", "timer_freq_hz", "io_mode", "dedicated_enabled",
        "fast_clock", "write_us", "read_us", "verify_errors",
        "first_mismatch_index", "expected", "actual", "ok_count",
        "wait_count", "fault_count", "error_count", "protocol_count",
        "last_ack", "last_data", "ctrl_stat",
    )
    result = dict(zip(keys, values))
    if result["magic"] != SWD_MEM_BENCH_MAGIC:
        raise RuntimeError(f"bad SWD memory raw block magic: 0x{result['magic']:08x}")
    data = response[1 + size:]
    return result, data


def print_swd_mem_bench(result):
    bytes_total = result["words"] * 4
    write_mbps = bytes_total / result["write_us"] if result["write_us"] else 0.0
    read_mbps = bytes_total / result["read_us"] if result["read_us"] else 0.0
    print(
        f"mode={result['mode']} status=0x{result['status']:08x} "
        f"addr=0x{result['address']:08x} words={result['words']} bytes={bytes_total}"
    )
    print(
        f"io_mode={result['io_mode']} dedicated={result['dedicated_enabled']} "
        f"fast_clock={result['fast_clock']} ctrl_stat=0x{result['ctrl_stat']:08x}"
    )
    print(
        f"write_us={result['write_us']} write_MBps={write_mbps:.3f} "
        f"read_us={result['read_us']} read_MBps={read_mbps:.3f}"
    )
    print(
        f"ack ok/wait/fault/error/protocol="
        f"{result['ok_count']}/{result['wait_count']}/{result['fault_count']}/"
        f"{result['error_count']}/{result['protocol_count']} "
        f"last_ack=0x{result['last_ack']:02x} last_data=0x{result['last_data']:08x}"
    )
    print(
        f"verify_errors={result['verify_errors']} "
        f"first_mismatch_index=0x{result['first_mismatch_index']:08x} "
        f"expected=0x{result['expected']:08x} actual=0x{result['actual']:08x}"
    )


def print_swd_mem_block(result, data_len=0):
    bytes_total = result["words"] * 4
    write_mbps = bytes_total / result["write_us"] if result["write_us"] else 0.0
    read_mbps = bytes_total / result["read_us"] if result["read_us"] else 0.0
    print(
        f"block mode={result['mode']} status=0x{result['status']:08x} "
        f"addr=0x{result['address']:08x} words={result['words']} bytes={bytes_total} data_len={data_len}"
    )
    print(
        f"io_mode={result['io_mode']} dedicated={result['dedicated_enabled']} "
        f"write_us={result['write_us']} write_MBps={write_mbps:.3f} "
        f"read_us={result['read_us']} read_MBps={read_mbps:.3f}"
    )
    print(
        f"ack ok/wait/fault/error/protocol="
        f"{result['ok_count']}/{result['wait_count']}/{result['fault_count']}/"
        f"{result['error_count']}/{result['protocol_count']} "
        f"last_ack=0x{result['last_ack']:02x} ctrl_stat=0x{result['ctrl_stat']:08x}"
    )


def swd_bench_transfer(dev, args):
    if not args.skip_mode:
        ctrl_set_swd_io_mode(dev, SWD_IO_MODES["dedicated"], args.clock_khz)
    if not args.skip_dap_init:
        dap_swd_init(dev, args.clock_khz * 1000, args.timeout_ms)

    result = dap_swd_bench_single_transfer(
        dev, args.swd_request, args.write_data, args.iterations, args.timeout_ms
    )
    print_swd_bench(result)


def swd_bench_transfer_generic(dev, args):
    restore_dedicated = (not args.skip_mode) and (not args.keep_mode)
    mode_clock_khz = int(args.mode_clock_khz or args.clock_khz)
    if not args.skip_mode:
        init_mode = "dedicated" if args.mode_clock_khz and not args.skip_dap_init else args.mode
        init_clock_khz = args.clock_khz if init_mode == "dedicated" else mode_clock_khz
        ctrl_set_swd_io_mode(dev, SWD_IO_MODES[init_mode], init_clock_khz)
    try:
        if not args.skip_dap_init:
            dap_swd_init(dev, args.clock_khz * 1000, args.timeout_ms)
        if not args.skip_mode and args.mode_clock_khz:
            ctrl_set_swd_io_mode(dev, SWD_IO_MODES[args.mode], mode_clock_khz)

        result = dap_swd_bench_single_transfer(
            dev,
            args.swd_request,
            args.write_data,
            args.iterations,
            args.timeout_ms,
            DAP_VENDOR_SWD_BENCH_GENERIC_TRANSFER,
        )
        print_swd_bench(result)
    finally:
        if restore_dedicated:
            ctrl_set_swd_io_mode(dev, SWD_IO_MODES["dedicated"], args.clock_khz)


def swd_mem_bench(dev, args):
    if not args.skip_mode:
        ctrl_set_swd_io_mode(dev, SWD_IO_MODES[args.mode], args.clock_khz)
    if not args.skip_dap_init:
        dap_swd_init(dev, args.clock_khz * 1000, args.timeout_ms)
    result = dap_swd_mem_bench(
        dev,
        SWD_MEM_BENCH_MODES[args.mem_mode],
        args.address,
        args.words,
        args.pattern_seed,
        args.timeout_ms,
    )
    print_swd_mem_bench(result)


def swd_mem_block(dev, args, raw=False):
    max_words = SWD_MEM_RAW_BLOCK_MAX_WORDS if raw else SWD_MEM_BLOCK_MAX_WORDS
    command_name = "swd-mem-raw-block" if raw else "swd-mem-block"
    block_func = dap_swd_mem_raw_block if raw else dap_swd_mem_block
    if args.words > max_words:
        raise RuntimeError(f"{command_name} supports at most {max_words} words per command")
    if not args.skip_mode:
        ctrl_set_swd_io_mode(dev, SWD_IO_MODES[args.mode], args.clock_khz)
    if not args.skip_dap_init:
        dap_swd_init(dev, args.clock_khz * 1000, args.timeout_ms)

    words = swd_mem_pattern_words(args.words, args.pattern_seed)
    payload = struct.pack("<" + ("I" * args.words), *words) if words else b""

    if args.mem_mode in ("write", "rw"):
        result, data = block_func(
            dev, SWD_MEM_BENCH_MODES["write"], args.address, args.words, payload, args.timeout_ms
        )
        print_swd_mem_block(result, len(data))
        if result["status"] != 0:
            return

    if args.mem_mode in ("read", "rw"):
        result, data = block_func(
            dev, SWD_MEM_BENCH_MODES["read"], args.address, args.words, b"", args.timeout_ms
        )
        print_swd_mem_block(result, len(data))
        if result["status"] != 0:
            return
        if len(data) < args.words * 4:
            raise RuntimeError(f"short readback: got {len(data)} expected {args.words * 4}")
        if args.mem_mode == "rw":
            got = list(struct.unpack_from("<" + ("I" * args.words), data, 0))
            mismatches = [(i, exp, actual) for i, (exp, actual) in enumerate(zip(words, got)) if exp != actual]
            if mismatches:
                i, exp, actual = mismatches[0]
                print(
                    f"verify=FAIL mismatches={len(mismatches)} first_index={i} "
                    f"expected=0x{exp:08x} actual=0x{actual:08x}"
                )
            else:
                print(f"verify=OK words={args.words}")


def trace_bytes(dev, info, timeout_ms):
    total = info["write_index"] * info["record_size"]
    out = bytearray()
    offset = 0
    while offset < total:
        chunk = dap_trace_read(dev, offset, min(255, total - offset), timeout_ms)
        if not chunk:
            break
        out += chunk
        offset += len(chunk)
    return bytes(out)


def decode_trace_records(raw, record_size):
    if record_size != TRACE_RECORD_SIZE:
        raise RuntimeError(f"unsupported trace record size {record_size}, expected {TRACE_RECORD_SIZE}")
    records = []
    for offset in range(0, len(raw) - (len(raw) % record_size), record_size):
        tag, arg, tick = struct.unpack_from(TRACE_RECORD_FMT, raw, offset)
        records.append((tag, arg, tick))
    return records


def write_trace_csv(records, timer_freq_hz, output_path):
    lines = ["tag,arg,absolute_tick,delta_tick,delta_ns"]
    previous = None
    for tag, arg, tick in records:
        delta_tick = 0 if previous is None else (tick - previous) & 0xFFFFFFFF
        delta_ns = (delta_tick * 1_000_000_000) / timer_freq_hz if timer_freq_hz else 0
        tag_name = TRACE_TAGS.get(tag, f"TAG_{tag}")
        lines.append(f"{tag_name},{arg},{tick},{delta_tick},{delta_ns:.1f}")
        previous = tick
    text = "\n".join(lines) + "\n"
    if output_path == "-":
        print(text, end="")
    else:
        with open(output_path, "w", encoding="utf-8") as f:
            f.write(text)


def swd_trace_idcode(dev, args):
    if not args.skip_mode:
        ctrl_set_swd_io_mode(dev, SWD_IO_MODES["dedicated"], args.clock_khz)
    if not args.skip_dap_init:
        dap_swd_init(dev, args.clock_khz * 1000, args.timeout_ms)

    dap_trace_clear(dev, args.timeout_ms)
    dap_trace_enable_idcode_once(dev, args.timeout_ms)
    idcode_result = dap_swd_read_dp_idcode(dev, args.timeout_ms)
    info = dap_trace_info(dev, args.timeout_ms)
    raw = trace_bytes(dev, info, args.timeout_ms)
    records = decode_trace_records(raw, info["record_size"])
    write_trace_csv(records, info["timer_freq_hz"], args.csv_output)

    if idcode_result["ack"] == DAP_TRANSFER_OK and idcode_result["data"] is not None:
        print(f"IDCODE=0x{idcode_result['data']:08x}", file=sys.stderr)
    else:
        print(
            f"IDCODE read ack=0x{idcode_result['ack']:02x} "
            f"count={idcode_result['transfer_count']} raw={idcode_result['raw'].hex()}",
            file=sys.stderr,
        )
    print(f"trace info: {info}", file=sys.stderr)


def rate_line(name, total, elapsed):
    mib = total / (1024 * 1024)
    mb_per_s = total / elapsed / 1_000_000
    return f"{name}: {mib:.2f} MiB in {elapsed:.3f}s, {mb_per_s:.2f} MB/s"


def rate3(value):
    value = int(value or 0)
    return f"{value} B/s, {value / 1_000_000:.3f} MB/s, {value / 1_048_576:.3f} MiB/s"


def hz3(value):
    value = int(value or 0)
    return f"{value} Hz, {value / 1_000_000:.3f} MHz"


def cache_hit_x1000(hit, miss):
    hit = int(hit or 0)
    miss = int(miss or 0)
    total = hit + miss
    return (hit * 1000) // total if total else 0


def prle_cache_scope_line(status, prefix, label):
    count = int(status.get(f"cache_{prefix}_count") or 0)
    l1_hit = int(status.get(f"cache_{prefix}_l1_hit") or 0)
    l1_miss = int(status.get(f"cache_{prefix}_l1_miss") or 0)
    l2_hit = int(status.get(f"cache_{prefix}_l2_hit") or 0)
    l2_miss = int(status.get(f"cache_{prefix}_l2_miss") or 0)
    l2_rd = int(status.get(f"cache_{prefix}_l2_rd") or 0)
    l2_wr = int(status.get(f"cache_{prefix}_l2_wr") or 0)
    return (
        f"{label}:count={count} "
        f"l1={l1_hit}/{l1_miss}/{cache_hit_x1000(l1_hit, l1_miss)} "
        f"l2={l2_hit}/{l2_miss}/{cache_hit_x1000(l2_hit, l2_miss)} "
        f"ext_rd/wr={l2_rd}/{l2_wr}"
    )


def raw_mem_format_from_args(args, default_data_width=16, default_layout="16x4"):
    data_width = args.data_width if args.data_width is not None else default_data_width
    layout_name = args.raw_layout if args.raw_layout is not None else default_layout
    layout = LA_RLE_LAYOUTS[layout_name]
    if data_width == 16 and layout_name == "16x4":
        return data_width, layout, layout_name
    if data_width == 8 and layout_name == "8x8":
        return data_width, layout, layout_name
    raise SystemExit(
        "raw-memory format must be either --data-width 16 --raw-layout 16x4 "
        "or --data-width 8 --raw-layout 8x8"
    )


def test_out_ep(interface, ep_out, label, seconds, chunk_size, timeout_ms):
    dev = find_device(interface)
    ctrl_reset(dev)
    ctrl_set_mode(dev, MODE_SINK)
    payload = bytes((i & 0xFF for i in range(chunk_size)))
    total = 0
    deadline = time.perf_counter() + seconds
    start = time.perf_counter()
    while time.perf_counter() < deadline:
        total += dev.write(ep_out, payload, timeout=timeout_ms)
    elapsed = time.perf_counter() - start
    ctrl_set_mode(dev, MODE_IDLE)
    print(rate_line(label, total, elapsed))
    print("device:", ctrl_stats(dev))
    usb.util.release_interface(dev, interface)


def test_out(dev, seconds, chunk_size, timeout_ms):
    ctrl_reset(dev)
    ctrl_set_mode(dev, MODE_SINK)
    payload = bytes((i & 0xFF for i in range(chunk_size)))
    total = 0
    deadline = time.perf_counter() + seconds
    start = time.perf_counter()
    while time.perf_counter() < deadline:
        total += dev.write(EP_OUT, payload, timeout=timeout_ms)
    elapsed = time.perf_counter() - start
    ctrl_set_mode(dev, MODE_IDLE)
    print(rate_line("PC -> P4 DAP bulk OUT", total, elapsed))
    print("device:", ctrl_stats(dev))


def test_in(dev, seconds, chunk_size, timeout_ms):
    ctrl_reset(dev)
    ctrl_set_mode(dev, MODE_SOURCE)
    total = 0
    deadline = time.perf_counter() + seconds
    start = time.perf_counter()
    while time.perf_counter() < deadline:
        total += len(dev.read(EP_IN, chunk_size, timeout=timeout_ms))
    elapsed = time.perf_counter() - start
    ctrl_set_mode(dev, MODE_IDLE)
    print(rate_line("P4 -> PC bulk IN", total, elapsed))
    print("device:", ctrl_stats(dev))


def test_in_async(seconds, chunk_size, timeout_ms, async_depth):
    test_multi_in_async(seconds, chunk_size, timeout_ms, async_depth, [EP_IN], INTERFACE_DAP)


def interfaces_for_endpoints(endpoints):
    interfaces = []
    if EP_IN in endpoints:
        interfaces.append(INTERFACE_DAP)
    if EP_BRIDGE_IN in endpoints or EP_BRIDGE_IN1 in endpoints:
        interfaces.append(INTERFACE_BRIDGE)
    if EP_LA_IN0 in endpoints or EP_LA_IN1 in endpoints:
        interfaces.append(INTERFACE_LA)
    return interfaces


def test_multi_in_async(seconds, chunk_size, timeout_ms, async_depth, endpoints, interface=INTERFACE_LA):
    if usb1 is None:
        raise RuntimeError("async IN requires python-libusb1: python -m pip install libusb1")

    context = usb1.USBContext()
    handle = context.openByVendorIDAndProductID(VID, PID)
    if handle is None:
        raise RuntimeError(f"device {VID:04x}:{PID:04x} not found")

    interfaces = []
    try:
        try:
            handle.setConfiguration(1)
        except usb1.USBError:
            pass
        interfaces = interfaces_for_endpoints(endpoints) if interface is None else [interface]
        for claimed_interface in interfaces:
            handle.claimInterface(claimed_interface)

        def ctrl_out(request, value=0):
            handle.controlWrite(CTRL_OUT, request, value, 0, b"", timeout=timeout_ms)

        ctrl_out(REQ_RESET)
        ctrl_out(REQ_SET_MODE, MODE_SOURCE)

        total = 0
        completed = {ep: 0 for ep in endpoints}
        stop = False
        deadline = time.perf_counter() + seconds

        def on_complete(transfer):
            nonlocal total, completed, stop
            status = transfer.getStatus()
            endpoint = transfer.getEndpoint()
            if status == usb1.TRANSFER_COMPLETED:
                total += transfer.getActualLength()
                completed[endpoint] += 1
                if time.perf_counter() < deadline:
                    transfer.submit()
                else:
                    stop = True
            elif status in (usb1.TRANSFER_CANCELLED, usb1.TRANSFER_NO_DEVICE):
                stop = True
            else:
                raise RuntimeError(f"async IN transfer failed: status={status}")

        transfers = []
        for endpoint in endpoints:
            for _ in range(async_depth):
                transfer = handle.getTransfer()
                transfer.setBulk(endpoint, chunk_size, callback=on_complete, timeout=timeout_ms)
                transfer.submit()
                transfers.append(transfer)

        start = time.perf_counter()
        while not stop:
            context.handleEventsTimeout(0.05)
            if time.perf_counter() >= deadline:
                stop = True

        for transfer in transfers:
            if transfer.isSubmitted():
                try:
                    transfer.cancel()
                except usb1.USBError:
                    pass
        while any(transfer.isSubmitted() for transfer in transfers):
            context.handleEventsTimeout(0.05)

        elapsed = time.perf_counter() - start
        ctrl_out(REQ_SET_MODE, MODE_IDLE)
        ep_names = ",".join(f"0x{endpoint:02x}" for endpoint in endpoints)
        print(rate_line(f"P4 -> PC bulk IN async depth {async_depth} eps {ep_names}", total, elapsed))
        print(f"completed async transfers: {completed}")
    finally:
        try:
            for claimed_interface in reversed(interfaces):
                handle.releaseInterface(claimed_interface)
        finally:
            handle.close()
            context.close()


def la_ep_in_bench(args):
    if usb1 is None:
        raise RuntimeError("la-ep-in-bench requires python-libusb1: python -m pip install libusb1")

    context = usb1.USBContext()
    handle = context.openByVendorIDAndProductID(VID, PID)
    if handle is None:
        context.close()
        raise RuntimeError(f"device {VID:04x}:{PID:04x} not found")

    def ctrl_out(request, value=0, index=0):
        handle.controlWrite(CTRL_OUT, request, value, index, b"", timeout=args.timeout_ms)

    def ctrl_cfg(selector, value):
        value = int(value)
        w_value = ((selector & 0x0F) << 12) | ((value >> 16) & 0x0FFF)
        w_index = value & 0xFFFF
        ctrl_out(REQ_LA_EP_IN_BENCH_CONFIG, w_value, w_index)

    def ctrl_status():
        raw = handle.controlRead(CTRL_IN, REQ_LA_EP_IN_BENCH_STATUS, 0, 0,
                                 struct.calcsize(LA_EP_IN_BENCH_FMT),
                                 timeout=args.timeout_ms)
        return la_ep_in_bench_decode(bytes(raw))

    async_depth = args.async_depth if args.async_depth > 0 else 8
    ep_count = max(1, min(int(args.ep_count), 2))
    endpoints = [EP_LA_IN0] if ep_count == 1 else [EP_LA_IN0, EP_LA_IN1]
    total = 0
    completed = 0
    completed_by_ep = {ep: 0 for ep in endpoints}
    errors = {}
    stop = False
    interfaces = []
    output_file = None
    sequence_stats = {
        "chunk_reads": 0,
        "chunk_bytes": 0,
        "blocks": 0,
        "bad_headers": 0,
        "invalid_headers": 0,
        "duplicates": 0,
        "missing_count": 0,
        "sorted_sequence_errors": 0,
        "pending_bytes": 0,
        "resync_bytes": 0,
        "first_sequence": None,
        "last_sequence": None,
        "last_sequence_sorted": None,
        "by_ep": {},
        "buffers": {},
        "sequences": set(),
    }

    try:
        try:
            handle.setConfiguration(1)
        except usb1.USBError:
            pass
        handle.claimInterface(INTERFACE_LA)
        interfaces.append(INTERFACE_LA)
        if args.output:
            output_file = open(args.output, "wb")
            if ep_count > 1:
                print(
                    "warning: --output with --ep-count=2 records USB completion order; "
                    "payload needs block sequence headers before it can be treated as waveform order",
                    file=sys.stderr,
                )

        ctrl_out(REQ_LA_EP_IN_BENCH_STOP)
        ctrl_cfg(3, LA_EP_IN_BENCH_SOURCES[args.source])
        ctrl_cfg(4, ep_count)
        ctrl_cfg(1, args.buffer_bytes)
        ctrl_cfg(2, args.block_bytes)
        ctrl_out(REQ_LA_EP_IN_BENCH_START)

        start_status = ctrl_status()
        if not args.quiet:
            print("la-ep-in-bench-start:", start_status)
        sequence_block_bytes = int(start_status.get("block_bytes") or args.block_bytes)

        deadline = time.perf_counter() + args.seconds

        def on_complete(transfer):
            nonlocal total, completed, completed_by_ep, stop
            status = transfer.getStatus()
            endpoint = transfer.getEndpoint()
            if status == usb1.TRANSFER_COMPLETED:
                actual = transfer.getActualLength()
                total += actual
                completed += 1
                completed_by_ep[endpoint] = completed_by_ep.get(endpoint, 0) + 1
                if output_file is not None and actual:
                    output_file.write(bytes(transfer.getBuffer()[:actual]))
                if args.validate_sequence and actual:
                    update_ep_in_sequence_stats(
                        sequence_stats, endpoint,
                        bytes(transfer.getBuffer()[:actual]),
                        sequence_block_bytes)
                if time.perf_counter() < deadline:
                    transfer.submit()
                else:
                    stop = True
            elif status in (usb1.TRANSFER_CANCELLED, usb1.TRANSFER_NO_DEVICE):
                stop = True
            else:
                errors[status] = errors.get(status, 0) + 1
                stop = True

        transfers = []
        for endpoint in endpoints:
            for _ in range(async_depth):
                transfer = handle.getTransfer()
                transfer.setBulk(endpoint, args.chunk_size, callback=on_complete,
                                 timeout=args.timeout_ms)
                transfer.submit()
                transfers.append(transfer)

        start = time.perf_counter()
        while not stop:
            context.handleEventsTimeout(0.05)
            if time.perf_counter() >= deadline:
                stop = True

        elapsed = time.perf_counter() - start
        ctrl_out(REQ_LA_EP_IN_BENCH_STOP)

        # Keep the host reads armed long enough for the device-side in-flight
        # EP85 transfer to complete after STOP. Canceling first leaves the
        # firmware with an in-flight endpoint and makes the next config fail.
        stop_status = None
        drain_deadline = time.perf_counter() + min(max(args.timeout_ms / 1000.0, 0.2), 2.0)
        while any(transfer.isSubmitted() for transfer in transfers):
            context.handleEventsTimeout(0.05)
            try:
                stop_status = ctrl_status()
                if stop_status.get("in_flight") == 0:
                    break
            except usb1.USBError:
                pass
            if time.perf_counter() >= drain_deadline:
                break
        for transfer in transfers:
            if transfer.isSubmitted():
                try:
                    transfer.cancel()
                except usb1.USBError:
                    pass
        while any(transfer.isSubmitted() for transfer in transfers):
            context.handleEventsTimeout(0.05)

        stop_status = stop_status or ctrl_status()
        if args.validate_sequence:
            finalize_ep_in_sequence_stats(sequence_stats)
        print(rate_line(
            f"P4 -> PC LA {ep_count}ep {args.source} source async depth {async_depth}",
            total, elapsed))
        print(
            "host:",
            f"completed={completed}",
            f"by_ep={{{', '.join(f'0x{ep:02x}: {count}' for ep, count in completed_by_ep.items())}}}",
            f"errors={errors}",
            f"chunk_size={args.chunk_size}",
            f"output={args.output or ''}",
        )
        if args.validate_sequence:
            print(
                "sequence:",
                f"blocks={sequence_stats['blocks']}",
                f"seqs={len(sequence_stats['sequences'])}",
                f"first={sequence_stats['first_sequence']}",
                f"last={sequence_stats['last_sequence_sorted']}",
                f"missing={sequence_stats['missing_count']}",
                f"sorted_errors={sequence_stats['sorted_sequence_errors']}",
                f"duplicates={sequence_stats['duplicates']}",
                f"bad_headers={sequence_stats['bad_headers']}",
                f"invalid_headers={sequence_stats['invalid_headers']}",
                f"pending_bytes={sequence_stats['pending_bytes']}",
                f"resync_bytes={sequence_stats['resync_bytes']}",
                f"chunks={sequence_stats['chunk_reads']}",
                f"by_ep={{{', '.join(f'0x{ep:02x}: {count}' for ep, count in sequence_stats['by_ep'].items())}}}",
            )
        print(
            "device:",
            f"bytes_completed={stop_status['bytes_completed']}",
            f"rate={rate3(stop_status['bytes_per_sec'])}",
            f"host_window_rate={rate3(int(stop_status['bytes_completed'] / elapsed) if elapsed > 0 else 0)}",
            f"submitted={stop_status['submit_count']}",
            f"completed={stop_status['complete_count']}",
            f"block={stop_status['block_bytes']}B",
            f"blocks={stop_status['block_count']}",
            f"ep_count={stop_status['ep_count']}",
            f"in_flight_mask=0x{stop_status['in_flight_mask']:x}",
            f"source={args.source}/{stop_status['source_mode']}",
            f"internal_alloc_ok={stop_status['internal_alloc_ok']}",
            f"synced={stop_status['synced_blocks']}",
            f"sync_complete={stop_status['sync_complete']}",
            f"sync_avg/max={stop_status['cache_sync_avg_us']}/{stop_status['cache_sync_max_us']}us",
            f"ring(free/ready/syncing/inflight)="
            f"{stop_status['ring_free_blocks']}/{stop_status['ring_ready_blocks']}/"
            f"{stop_status['ring_syncing_blocks']}/{stop_status['ring_inflight_blocks']}",
            f"ring_wrap={stop_status['ring_wrap_count']}",
            f"ring_resync={stop_status['ring_resync_count']}",
            f"claim_fail={stop_status['claim_fail_count']}",
            f"xfer_fail={stop_status['xfer_fail_count']}",
            f"stale={stop_status['stale_complete_count']}",
            f"last_error={stop_status['last_error']}",
        )
        if not args.quiet:
            print("la-ep-in-bench-stop:", stop_status)
    finally:
        try:
            try:
                ctrl_out(REQ_LA_EP_IN_BENCH_STOP)
            except Exception:
                pass
            if output_file is not None:
                output_file.close()
            for claimed_interface in reversed(interfaces):
                try:
                    handle.releaseInterface(claimed_interface)
                except Exception:
                    pass
        finally:
            handle.close()
            context.close()


def test_multi_out_async(seconds, chunk_size, timeout_ms, async_depth, endpoints, interface=INTERFACE_BRIDGE):
    if usb1 is None:
        raise RuntimeError("async OUT requires python-libusb1: python -m pip install libusb1")

    context = usb1.USBContext()
    handle = context.openByVendorIDAndProductID(VID, PID)
    if handle is None:
        raise RuntimeError(f"device {VID:04x}:{PID:04x} not found")

    try:
        try:
            handle.setConfiguration(1)
        except usb1.USBError:
            pass
        handle.claimInterface(interface)

        def ctrl_out(request, value=0):
            handle.controlWrite(CTRL_OUT, request, value, 0, b"", timeout=timeout_ms)

        ctrl_out(REQ_RESET)
        ctrl_out(REQ_SET_MODE, MODE_SINK)

        total = 0
        completed = {ep: 0 for ep in endpoints}
        stop = False
        deadline = time.perf_counter() + seconds
        payload = bytes((i & 0xFF for i in range(chunk_size)))

        def on_complete(transfer):
            nonlocal total, completed, stop
            status = transfer.getStatus()
            endpoint = transfer.getEndpoint()
            if status == usb1.TRANSFER_COMPLETED:
                total += transfer.getActualLength()
                completed[endpoint] += 1
                if time.perf_counter() < deadline:
                    transfer.submit()
                else:
                    stop = True
            elif status in (usb1.TRANSFER_CANCELLED, usb1.TRANSFER_NO_DEVICE):
                stop = True
            else:
                raise RuntimeError(f"async OUT transfer failed: status={status}")

        transfers = []
        for endpoint in endpoints:
            for _ in range(async_depth):
                transfer = handle.getTransfer()
                transfer.setBulk(endpoint, payload, callback=on_complete, timeout=timeout_ms)
                transfer.submit()
                transfers.append(transfer)

        start = time.perf_counter()
        while not stop:
            context.handleEventsTimeout(0.05)
            if time.perf_counter() >= deadline:
                stop = True

        for transfer in transfers:
            if transfer.isSubmitted():
                try:
                    transfer.cancel()
                except usb1.USBError:
                    pass
        while any(transfer.isSubmitted() for transfer in transfers):
            context.handleEventsTimeout(0.05)

        elapsed = time.perf_counter() - start
        ctrl_out(REQ_SET_MODE, MODE_IDLE)
        ep_names = ",".join(f"0x{endpoint:02x}" for endpoint in endpoints)
        print(rate_line(f"PC -> P4 bulk OUT async depth {async_depth} eps {ep_names}", total, elapsed))
        print(f"completed async transfers: {completed}")
    finally:
        try:
            handle.releaseInterface(interface)
        finally:
            handle.close()
            context.close()


def test_echo(dev, seconds, chunk_size, timeout_ms):
    ctrl_reset(dev)
    ctrl_set_mode(dev, MODE_ECHO)
    payload = bytes((0xA5 ^ i) & 0xFF for i in range(chunk_size))
    total = 0
    deadline = time.perf_counter() + seconds
    start = time.perf_counter()
    while time.perf_counter() < deadline:
        written = dev.write(EP_OUT, payload, timeout=timeout_ms)
        got = bytes(dev.read(EP_IN, written, timeout=timeout_ms))
        if got != payload[:written]:
            raise RuntimeError("echo data mismatch")
        total += written
    elapsed = time.perf_counter() - start
    ctrl_set_mode(dev, MODE_IDLE)
    print(rate_line("echo round-trip payload", total, elapsed))
    print("device:", ctrl_stats(dev))


def main():
    parser = argparse.ArgumentParser(description="HBProbe ESP32-P4 USB HS bulk benchmark")
    parser.add_argument("direction", choices=(
        "out", "dapout", "bridgeout", "bridgeout1", "laout",
        "in", "dapin", "bridgein", "bridgein1", "lain", "multiin", "triplein", "allin", "echo", "stats",
        "usb-debug-status", "usb-dwc2-status", "psram-bench", "psram-bench-matrix", "psram-dma-ring-bench", "psram-dma2d-bench",
        "psram-reg-dump",
        "swd-status", "swd-mode", "swd-spi", "swd-delay", "boot-rom",
        "trace-clear", "trace-enable-idcode-once", "trace-disable", "trace-info", "trace-read",
        "swd-trace-idcode", "swd-bench-transfer", "swd-bench-transfer-generic",
        "swd-mem-bench", "swd-mem-block", "swd-mem-raw-block",
        "la-start", "la-stop", "la-status", "la-reset", "la-rx-start",
        "la-capture", "la-product-capture", "la-capture-pattern", "la-capture-raw-buffer",
        "la-capture-auto", "la-hbview-capture", "la-trigger-matrix-selftest",
        "la-validate-counter",
        "la-parlio-rle-psram-bench", "la-pack-bench", "la-rle-bench",
        "la-word-rle-bench", "la-ep-in-bench",
        "la-bench-rx", "la-bench-raw-mem", "la-bench-gpio-trigger",
        "la-pattern-clock-start", "la-pattern-clock-stop",
        "la-hw-pattern-start", "la-hw-pattern-stop", "la-hw-pattern-info",
        "la-raw-pattern-verify", "la-raw-to-sr",
        "la-debug-reorder",
        "la-debug-pattern",
        "la-loopback-set", "la-loopback-off", "la-loopback-info",
        "la-pattern-start", "la-pattern-stop", "la-pattern-info",
        "gpio-pin", "gpio-read", "gpio-loopback-read", "gpio-square"
    ))
    parser.add_argument("-t", "--seconds", type=float, default=10.0)
    parser.add_argument("-s", "--chunk-size", type=int, default=256 * 1024)
    parser.add_argument("--timeout-ms", type=int, default=2000)
    parser.add_argument("--quiet", action="store_true",
                        help="suppress per-frame LA capture logs")
    parser.add_argument("--force-streaming", action="store_true",
                        help="allow legacy normal LA streaming above the safe bandwidth guard for diagnostics")
    parser.add_argument("--legacy-streaming", action="store_true",
                        help="run the old normal LA streaming path instead of the product LA capture governor")
    parser.add_argument("--comp-policy", choices=sorted(LA_COMP_POLICIES), default="auto",
                        help="normal LA streaming compression policy")
    parser.add_argument("--async-depth", type=int, default=0,
                        help="use this many queued libusb async transfers for async endpoints")
    parser.add_argument("--source", choices=sorted(LA_EP_IN_BENCH_SOURCES), default="psram",
                        help="data source for la-ep-in-bench")
    parser.add_argument("--ep-count", type=int, choices=(1, 2), default=1,
                        help="number of LA IN endpoints for la-ep-in-bench")
    parser.add_argument("--mode", default="dedicated",
                        help="SWD I/O mode, LA RX/raw-memory mode, or PRLE mode copy/direct-internal-pair")
    parser.add_argument("--clock-khz", type=int, default=10000,
                        help="CMSIS-DAP/SWD adapter clock in kHz")
    parser.add_argument("--mode-clock-khz", type=int, default=0,
                        help="for swd-bench-transfer-generic, set experimental SWD I/O mode clock separately")
    parser.add_argument("--sample-rate-hz", type=int, default=10_000_000,
                        help="LA PARLIO sample rate in Hz")
    parser.add_argument("--sample-rate", dest="sample_rate_hz", type=int,
                        help="alias for --sample-rate-hz")
    parser.add_argument("--buffer-bytes", type=int, default=4 * 1024 * 1024,
                        help="buffer size for la-bench-raw-mem copy/direct modes")
    parser.add_argument("--block-bytes", type=int, default=65024,
                        help="PSRAM sample block size for la-ep-in-bench")
    parser.add_argument("--validate-sequence", action="store_true",
                        help="validate sequenced PSRAM blocks for la-ep-in-bench")
    parser.add_argument("--dma-burst", type=int, choices=(16, 32, 64, 128), default=32,
                        help="GDMA burst size for psram-bench")
    parser.add_argument("--chunk-bytes", type=int, choices=(64, 256, 1024, 2048, 4096, 8192, 32768),
                        default=32768,
                        help="CPU/internal chunk size for psram-bench")
    parser.add_argument("--dma-transfer-bytes", "--descriptor-size", dest="dma_transfer_bytes",
                        type=int, choices=(2048, 4095, 8192), default=4095,
                        help="single DMA request size for psram-bench")
    parser.add_argument("--ring-descriptor-bytes", type=int,
                        choices=(4095, 8192, 16384, 32768, 65536),
                        help="logical payload bytes per mounted buffer for psram-dma-ring-bench")
    parser.add_argument("--ring-whole-buffer", action="store_true",
                        help="mount the full psram-dma-ring-bench buffer in one GDMA mount call")
    parser.add_argument("--alignment-bytes", "--alignment", dest="alignment_bytes",
                        type=int, choices=(64, 256, 2048), default=64,
                        help="PSRAM buffer alignment for psram-bench")
    parser.add_argument("--outstanding", type=int, choices=(1, 2, 4, 8), default=1,
                        help="async outstanding/backlog for psram-bench")
    parser.add_argument("--outstanding-values", type=lambda value: [int(v) for v in value.split(",")],
                        help="comma-separated outstanding values for psram-bench-matrix")
    parser.add_argument("--page-cross", action="store_true",
                        help="offset PSRAM addresses so transfers cross 2KB page boundaries")
    parser.add_argument("--limit", type=int, default=0,
                        help="limit psram-bench-matrix to the first N points")
    parser.add_argument("--verify", action="store_true",
                        help="verify psram-bench DMA copy results after timed transfers")
    parser.add_argument("--link-in-internal", action="store_true",
                        help="allocate psram-dma-ring-bench link items in internal DMA memory")
    parser.add_argument("--priority", type=int, default=5,
                        help="GDMA priority for psram-dma-ring-bench")
    parser.add_argument("--weight", type=int, default=0,
                        help="GDMA arbitration weight for psram-dma-ring-bench")
    parser.add_argument("--payload-bytes", type=int, default=LA_RAW_DIRECT_DEFAULT_PAYLOAD_BYTES,
                        help="direct PSRAM payload size for raw-buffer capture modes")
    parser.add_argument("--target-bytes", type=lambda value: int(value, 0), default=0,
                        help="auto-stop target bytes for la-bench-raw-mem")
    parser.add_argument("--auto-stop", action="store_true",
                        help="let firmware stop raw-memory benchmark at target/full without host stop")
    parser.add_argument("--setup-only", action="store_true",
                        help="for direct raw-memory modes, stop immediately after receive setup succeeds")
    parser.add_argument("--rx-bytes", type=int, choices=(4096, 8192, 16384, 32768),
                        default=4096,
                        help="PARLIO receive size for la-bench-raw-mem only")
    parser.add_argument("--rx-clock", choices=("internal", "external"), default="internal",
                        help="raw-memory capture clock source")
    parser.add_argument("--rx-clk-gpio", type=int, default=16,
                        help="external raw-memory RX clock input GPIO")
    parser.add_argument("--rx-sample-edge", choices=("neg", "pos"), default="neg",
                        help="sample edge for external raw-memory RX clock")
    parser.add_argument("--data-width", type=int, choices=(8, 16),
                        help="benchmark-only PARLIO data width for raw-memory capture")
    parser.add_argument("--raw-layout", choices=sorted(LA_RLE_LAYOUTS),
                        help="benchmark-only BitScrambler raw-memory layout")
    parser.add_argument("--word-bits", type=int, choices=(8, 16, 32, 64), default=64,
                        help="word size for la-word-rle-bench")
    parser.add_argument("--word-iterations", type=int, default=10,
                        help="scan iterations for la-word-rle-bench")
    parser.add_argument("--word-buffer-bytes", type=int, default=32 * 1024,
                        help="internal RAM synthetic raw block size for la-word-rle-bench")
    parser.add_argument("--word-path",
                        choices=("channel-major-direct", "cpu-deinterleave-bs",
                                 "dma2d-4bpp-gather", "dma2d-pair-gather",
                                 "group-word-direct", "group-word-direct-dual",
                                 "group-word-direct-dual-entropy",
                                 "pair-word-direct",
                                 "pair-word-direct-dual-entropy",
                                 "quad-word-direct",
                                 "quad-word-direct-dual-entropy",
                                 "cpu-channel-major-pack",
                                 "prle-pair-frame-ab"),
                        default="channel-major-direct",
                        help="word-RLE benchmark path")
    parser.add_argument("--skip-capture", action="store_true",
                        help="deprecated no-op for la-word-rle-bench")
    parser.add_argument("--pattern-clock", action="store_true",
                        help="deprecated no-op for la-word-rle-bench")
    parser.add_argument("--base-hz", type=int, default=20_000_000,
                        help="base frequency for LA pattern clock output on GPIO26")
    parser.add_argument("--hw-kind", choices=sorted(LA_HW_PATTERN_KINDS), default="pwm",
                        help="hardware pattern source for GPIO26..29")
    parser.add_argument("--counter-kind", choices=("gray16", "counter16"), default="gray16",
                        help="counter source kind for la-validate-counter")
    parser.add_argument("--counter-mask", default="auto",
                        help="counter validation bit mask, e.g. 0x007f; auto uses PRLE enabled channel mask")
    parser.add_argument("--counter-max-repeat", type=int, default=1,
                        help="maximum allowed consecutive identical counter samples")
    parser.add_argument("--validate-rx-sample-edge", choices=("pos", "neg"), default="pos",
                        help="external RX sample edge used by la-validate-counter")
    parser.add_argument("--uart-baud", type=int, default=115200,
                        help="UART baud rate for la-hw-pattern-start --hw-kind uart")
    parser.add_argument("--i2c-clock-hz", type=int, default=100000,
                        help="I2C SCL rate for la-hw-pattern-start --hw-kind i2c")
    parser.add_argument("--trigger-channel", type=int, default=0,
                        help="LA channel used as GPIO trigger source")
    parser.add_argument("--trigger-gpio", type=int,
                        help="optional separate GPIO trigger input; omit for same-pad LA input")
    parser.add_argument("--edge", choices=("rising", "falling", "either"), default="either",
                        help="GPIO trigger edge")
    parser.add_argument("--post-samples", type=int, default=100000,
                        help="post-trigger samples before stopping capture benchmark")
    parser.add_argument("--pre-samples", type=int, default=0,
                        help="pre-trigger samples kept by PC-side trigger window extraction")
    parser.add_argument("--trigger-search-margin-samples", type=int, default=4096,
                        help="extra samples before firmware trigger snapshot searched for PC-side edge selection")
    parser.add_argument("--debug-toggle-gpio", type=int,
                        help="optional GPIO toggled immediately in the trigger ISR")
    parser.add_argument("--trigger", choices=("none", "gpio", "pc"), default="none",
                        help="trigger mode: pc searches captured samples on host; gpio uses firmware coarse GPIO trigger plus host search")
    parser.add_argument("--no-trigger-sample-search", dest="trigger_sample_search",
                        action="store_false",
                        help="disable PC-side trigger edge search/window extraction")
    parser.set_defaults(trigger_sample_search=True)
    parser.add_argument("--read-window", choices=("none", "first", "last"), default="none",
                        help="optional raw-buffer readback window")
    parser.add_argument("--output",
                        help="output file for optional raw-buffer readback")
    parser.add_argument("--input",
                        help="input raw BitScrambler file for la-raw-to-sr")
    parser.add_argument("--sr-output",
                        help="write a sigrok .sr file from raw-buffer readback or la-raw-to-sr")
    parser.add_argument("--summary-json",
                        help="write structured capture result JSON for CLI/HBView integration")
    parser.add_argument("--no-product-artifacts", action="store_true",
                        help="for la-product-capture, do not auto-create summary/prle/sr/dsl artifact paths")
    parser.add_argument("--hbview-output-dir", default="capture",
                        help="output directory for la-hbview-capture artifacts")
    parser.add_argument("--capture-name",
                        help="base artifact name for la-hbview-capture")
    parser.add_argument("--sigrok-decode",
                        help="optional sigrok-cli decoder spec, e.g. spi:wordsize=8:cs=D0:clk=D1:mosi=D2")
    parser.add_argument("--read-bytes", type=int, default=64 * 1024,
                        help="bytes to read back from raw memory for validation")
    parser.add_argument("--read-all", action="store_true",
                        help="read all valid bounded raw-buffer bytes instead of --read-bytes")
    parser.add_argument("--entropy-probe-bytes", type=lambda value: int(value, 0),
                        default=1024 * 1024,
                        help="bytes captured by la-capture-auto before choosing PRLE or raw-buffer")
    parser.add_argument("--entropy-threshold-x1000", type=int, default=1500,
                        help="la-capture-auto treats PRLE ratio at or below this value as high entropy")
    parser.add_argument("--raw-stop-guard-bytes", type=lambda value: int(value, 0),
                        default=LA_RAW_DIRECT_STOP_GUARD_BYTES,
                        help="guard bytes left unused in high-entropy direct raw-buffer auto mode")
    parser.add_argument("--product-storage-bytes", type=lambda value: int(value, 0),
                        default=LA_PRODUCT_DEFAULT_STORAGE_BYTES,
                        help="minimum bounded LA product storage for product capture paths")
    parser.add_argument("--max-error-pct", type=float, default=5.0,
                        help="maximum per-channel validation error percentage")
    parser.add_argument("--control-chunk-size", type=int, default=1024,
                        help="control transfer chunk size for LA debug capture readback")
    parser.add_argument("--raw-byte-offset", type=int, default=0,
                        help="0..7 byte offset used when decoding LA debug raw output")
    parser.add_argument("--auto-byte-offset", action="store_true",
                        help="for static LA debug checks, scan 0..7 byte offsets and use the best match")
    parser.add_argument("--raw-output",
                        help="write raw BitScrambler output block to this file for la-debug-reorder")
    parser.add_argument("--decoded-output",
                        help="write decoded 16-bit sample CSV to this file for la-debug-reorder")
    parser.add_argument("--preview-samples", type=int, default=16,
                        help="number of decoded samples to print for la-debug-reorder")
    parser.add_argument("--discard-samples", type=int, default=512,
                        help="initial samples ignored by la-validate-counter")
    parser.add_argument("--expected-pattern",
                        choices=("none", "static-low", "static-high", "counter16",
                                 "alternating-aaaa-5555", "walking-channel"),
                        default="none",
                        help="optional expected decoded sample pattern for la-debug-reorder")
    parser.add_argument("--expected-static-mask", type=lambda value: int(value, 0),
                        help="expected static 16-bit sample mask for la-debug-reorder")
    parser.add_argument("--expected-dynamic-pattern",
                        choices=("none", "alt-5a", "counter", "walking"),
                        default="none",
                        help="optional expected masked dynamic pattern for la-debug-reorder")
    parser.add_argument("--compare-mask", type=lambda value: int(value, 0), default=0xFFFF,
                        help="bit mask selecting channels to compare for --expected-static-mask")
    parser.add_argument("--pattern-shift", type=int, default=0,
                        help="right shift after applying --compare-mask for dynamic pattern checks")
    parser.add_argument("--pattern-mode", choices=sorted(LA_PATTERN_MODES), default="counter",
                        help="pattern generator mode for la-pattern-start/la-debug-pattern")
    parser.add_argument("--pattern-frequency-hz", type=int, default=10000,
                        help="GPIO26..29 pattern update frequency for la-pattern-start/la-debug-pattern")
    parser.add_argument("--pack-pattern", choices=sorted(LA_PACK_PATTERNS), default="random",
                        help="synthetic raw block pattern for la-pack-bench")
    parser.add_argument("--rle-layout", choices=sorted(LA_RLE_LAYOUTS), default="16x4",
                        help="synthetic BitScrambler layout model for la-rle-bench/la-word-rle-bench")
    parser.add_argument("--rle-scenario", choices=sorted(LA_RLE_SCENARIOS), default="spi-dense",
                        help="synthetic protocol waveform for la-rle-bench")
    parser.add_argument("--rle-impl", choices=sorted(LA_RLE_IMPLS), default="bitwise",
                        help="codec implementation for la-rle-bench")
    parser.add_argument("--active-channels", type=int, default=16,
                        help="active channel count for la-rle-bench/la-word-rle-bench")
    parser.add_argument("--spi-clock-hz", type=int, default=10_000_000,
                        help="synthetic SPI clock for la-rle-bench/la-word-rle-bench")
    parser.add_argument("--spi-burst-bytes", type=int, default=64,
                        help="SPI bytes per CS-low burst for la-rle-bench/la-word-rle-bench")
    parser.add_argument("--spi-gap-bits", type=int, default=8,
                        help="CS-high gap in SPI bit times for la-rle-bench/la-word-rle-bench")
    parser.add_argument("--psram-buffer-bytes", type=int, default=1024 * 1024,
                        help="PSRAM ring size for la-rle-bench encoded output")
    parser.add_argument("--stream-usb", action="store_true",
                        help="for la-parlio-rle-psram-bench, stream finalized PRLE PSRAM blocks over LA EP IN")
    parser.add_argument("--fake-usb-stream", action="store_true",
                        help="for la-parlio-rle-psram-bench, consume finalized PRLE PSRAM blocks without EP IN xfer")
    parser.add_argument("--stream-after-stop", action="store_true",
                        help="for PRLE bounded-full tests, start LA EP IN drain only after capture stops")
    parser.add_argument("--psram-readback", action="store_true",
                        help="for la-parlio-rle-psram-bench, read finalized PRLE PSRAM blocks over EP0 after capture stops")
    parser.add_argument("--stream-ep-count", type=int, choices=(1, 2), default=2,
                        help="LA EP IN count used by PRLE USB stream")
    parser.add_argument("--stream-chunk-size", type=int,
                        default=LA_PRLE_DEFAULT_STREAM_CHUNK_SIZE,
                        help="host bulk read size for PRLE USB stream blocks")
    parser.add_argument("--stream-timeout-ms", type=int, default=50,
                        help="per-endpoint host bulk read timeout for PRLE USB stream")
    parser.add_argument("--stream-drain-seconds", type=float, default=2.0,
                        help="time to drain PRLE USB stream after capture stop")
    parser.add_argument("--no-active-status-poll", action="store_true",
                        help="for la-parlio-rle-psram-bench, avoid EP0 status polling while capture is active")
    parser.add_argument("--prle-async-stream", action="store_true",
                        help="use python-libusb1 async IN transfers for PRLE USB stream")
    parser.add_argument("--cache-counters", action="store_true",
                        help="enable ESP32-P4 L1/L2 DBUS cache counters for PRLE hot scopes")
    parser.add_argument("--prle-profile-counters", action="store_true",
                        help="enable PRLE entropy/RLE/raw profile counters")
    parser.add_argument("--prle-force-rle", action="store_true",
                        help="benchmark-only: bypass PRLE entropy raw-force and attempt pair RLE")
    parser.add_argument("--prle-force-group-raw", action="store_true",
                        help="diagnostic: force PRLE direct-block group-raw frames")
    parser.add_argument("--synthetic-mode",
                        choices=tuple(sorted(LA_PRLE_SYNTHETIC_MODES)),
                        default="all_raw_direct",
                        help="synthetic raw block pattern for la-parlio-rle-psram-bench")
    parser.add_argument("--raw-pairs", default="",
                        help="comma-separated PRLE pair indexes forced to RAW, e.g. 2,3")
    parser.add_argument("--pair-policy", default="",
                        help="comma-separated PRLE pair policy entries mix/raw, pair0 first")
    parser.add_argument("--enabled-channels", default="",
                        help="comma-separated physical D channels, or hex bitmask, enabled for PRLE product capture")
    parser.add_argument("--raw-channels", default="",
                        help="comma-separated physical D channels, or hex bitmask, requested RAW; P4 resolves runtime lane packing")
    parser.add_argument("--validate-prle-continuity", action="store_true",
                        help="decode streamed PRLE blocks and validate counter/gray sample continuity")
    parser.add_argument("--infer-gray-map", action="store_true",
                        help="decode streamed PRLE blocks and infer Gray16 channel permutation/XOR diagnostics")
    parser.add_argument("--infer-gray-map-samples", type=int, default=65536,
                        help="sample window used by --infer-gray-map")
    parser.add_argument("--prle-output",
                        help="write streamed fixed-size PRLE PSRAM blocks in sequence order")
    parser.add_argument("--pattern-settle-seconds", type=float, default=0.02,
                        help="delay after starting pattern before LA debug capture")
    parser.add_argument("--no-la-soft-cleanup", action="store_true",
                        help="diagnostic only: skip LA soft cleanup before internal pattern validation")
    parser.add_argument("--la-soft-cleanup-settle-seconds", type=float, default=0.05,
                        help="settle delay after LA soft cleanup before restarting internal pattern sources")
    parser.add_argument("--loopback-mask", type=lambda value: int(value, 0), default=0,
                        help="4-bit GPIO26..29 static output mask for la-loopback-set")
    parser.add_argument("--gpio", type=int, default=48,
                        help="GPIO number for gpio-pin/gpio-read/gpio-square")
    parser.add_argument("--gpio-mode", choices=("input", "low", "high"), default="input",
                        help="GPIO mode for gpio-pin")
    parser.add_argument("--src-gpio", type=int, default=27,
                        help="source GPIO output for gpio-loopback-read")
    parser.add_argument("--dst-gpio", type=int, default=48,
                        help="destination GPIO input for gpio-loopback-read")
    parser.add_argument("--settle-seconds", type=float, default=0.01,
                        help="settle time between GPIO output change and input read")
    parser.add_argument("--frequency-hz", type=float, default=100.0,
                        help="square-wave frequency for gpio-square")
    parser.add_argument("--selector", type=int, default=0,
                        help="SWD delay selector: 0 clear, 1 line, 2 write, 3 read, 4 cycle, 5 all")
    parser.add_argument("--delay", type=int, default=0,
                        help="SWD delay override value")
    parser.add_argument("--iterations", type=int, default=1000,
                        help="benchmark iterations for swd-bench-transfer")
    parser.add_argument("--swd-request", type=lambda value: int(value, 0), default=0x02,
                        help="raw SWD transfer request bits, default 0x02 for DP IDCODE read")
    parser.add_argument("--write-data", type=lambda value: int(value, 0), default=0,
                        help="write data used when --swd-request is a write transfer")
    parser.add_argument("--mem-mode", choices=sorted(SWD_MEM_BENCH_MODES), default="rw",
                        help="memory benchmark mode for swd-mem-bench")
    parser.add_argument("--address", type=lambda value: int(value, 0), default=0x20000000,
                        help="target memory address for swd-mem-bench")
    parser.add_argument("--words", type=lambda value: int(value, 0), default=1024,
                        help="32-bit word count for swd-mem-bench")
    parser.add_argument("--pattern-seed", type=lambda value: int(value, 0), default=0x13572468,
                        help="deterministic pattern seed for swd-mem-bench")
    parser.add_argument("--offset", type=int, default=0,
                        help="trace-read byte offset")
    parser.add_argument("--length", type=int, default=255,
                        help="trace-read byte length")
    parser.add_argument("--csv-output", default="swd_idcode_trace.csv",
                        help="CSV output path for swd-trace-idcode, or '-' for stdout")
    parser.add_argument("--skip-dap-init", action="store_true",
                        help="do not send CMSIS-DAP connect/clock/configure before IDCODE read")
    parser.add_argument("--skip-mode", action="store_true",
                        help="do not force HBProbe SWD I/O mode before the command")
    parser.add_argument("--keep-mode", action="store_true",
                        help="for swd-bench-transfer-generic, leave the selected experimental mode active")
    args = parser.parse_args()

    if args.direction == "la-debug-reorder":
        la_debug_reorder_capture(args)
        return
    if args.direction == "la-debug-pattern":
        la_debug_pattern_capture(args)
        return
    if args.direction == "la-capture-pattern":
        la_capture_pattern(args)
        return
    if args.direction == "la-capture":
        la_capture(args)
        return
    if args.direction == "la-product-capture":
        la_product_capture(args)
        return
    if args.direction == "la-capture-raw-buffer":
        la_capture_raw_buffer(args)
        return
    if args.direction == "la-capture-auto":
        la_capture_auto(args)
        return
    if args.direction == "la-hbview-capture":
        la_hbview_capture(args)
        return
    if args.direction == "la-trigger-matrix-selftest":
        la_trigger_matrix_selftest(args)
        return
    if args.direction == "la-validate-counter":
        la_validate_counter(args)
        return
    if args.direction == "la-parlio-rle-psram-bench":
        la_parlio_rle_psram_bench(args)
        return
    if args.direction == "la-pack-bench":
        la_pack_bench(args)
        return
    if args.direction == "la-rle-bench":
        la_rle_bench(args)
        return
    if args.direction == "la-word-rle-bench":
        la_word_rle_bench(args)
        return
    if args.direction == "la-ep-in-bench":
        la_ep_in_bench(args)
        return
    if args.direction == "psram-bench":
        psram_bench(args)
        return
    if args.direction == "psram-bench-matrix":
        psram_bench_matrix(args)
        return
    if args.direction == "psram-dma-ring-bench":
        psram_dma_ring_bench(args)
        return
    if args.direction == "psram-dma2d-bench":
        psram_dma2d_bench(args)
        return
    if args.direction == "psram-reg-dump":
        psram_reg_dump(args)
        return
    if args.direction == "la-bench-rx":
        la_bench_rx(args)
        return
    if args.direction == "la-rx-start":
        la_rx_start(args)
        return
    if args.direction == "la-bench-raw-mem":
        la_bench_raw_mem(args)
        return
    if args.direction == "la-bench-gpio-trigger":
        la_bench_gpio_trigger(args)
        return
    if args.direction == "la-pattern-clock-start":
        la_pattern_clock_start(args)
        return
    if args.direction == "la-pattern-clock-stop":
        la_pattern_clock_stop(args)
        return
    if args.direction == "la-hw-pattern-start":
        la_hw_pattern_start(args)
        return
    if args.direction == "la-hw-pattern-stop":
        la_hw_pattern_stop(args)
        return
    if args.direction == "la-hw-pattern-info":
        la_hw_pattern_info(args)
        return
    if args.direction == "la-raw-pattern-verify":
        la_raw_pattern_verify(args)
        return
    if args.direction == "la-raw-to-sr":
        la_raw_to_sr(args)
        return
    if args.direction == "usb-debug-status":
        dev = find_device(claim=False, configure=False)
        print(ctrl_usb_debug_status(dev))
        return
    if args.direction == "usb-dwc2-status":
        dev = find_device(claim=False, configure=False)
        print_usb_dwc2_status(ctrl_usb_dwc2_status(dev))
        return
    if args.direction == "gpio-pin":
        gpio_pin_test(args)
        return
    if args.direction == "gpio-read":
        gpio_pin_read(args)
        return
    if args.direction == "gpio-loopback-read":
        gpio_loopback_read(args)
        return
    if args.direction == "gpio-square":
        gpio_square_wave(args)
        return
    if args.direction in ("la-loopback-set", "la-loopback-off", "la-loopback-info"):
        dev = find_device(INTERFACE_LA, claim=False, configure=False)
        if args.direction == "la-loopback-set":
            ctrl_la_loopback_set(dev, True, args.loopback_mask)
        elif args.direction == "la-loopback-off":
            ctrl_la_loopback_set(dev, False, 0)
        print(ctrl_la_loopback_info(dev))
        return
    if args.direction in ("la-pattern-start", "la-pattern-stop", "la-pattern-info"):
        dev = find_device(INTERFACE_LA, claim=False, configure=False)
        if args.direction == "la-pattern-start":
            ctrl_la_pattern_start(dev, args.pattern_mode, args.pattern_frequency_hz)
        elif args.direction == "la-pattern-stop":
            ctrl_la_pattern_stop(dev)
        print(ctrl_la_pattern_info(dev))
        return
    if args.direction in ("la-start", "la-stop", "la-status", "la-reset"):
        dev = find_device(INTERFACE_LA, claim=False, configure=False)
        if args.direction == "la-start":
            ctrl_la_comp_policy(dev, LA_COMP_POLICIES[args.comp_policy])
            try:
                ctrl_la_start(dev, args.sample_rate_hz)
            except usb.core.USBError as exc:
                status = ctrl_la_status(dev)
                print("la-start-error:", exc, status)
                raise SystemExit(2)
        elif args.direction == "la-stop":
            ctrl_la_stop(dev)
        elif args.direction == "la-reset":
            ctrl_la_reset(dev)
        print(ctrl_la_status(dev))
        return

    if args.direction in ("in", "dapin") and args.async_depth > 0:
        test_in_async(args.seconds, args.chunk_size, args.timeout_ms, args.async_depth)
        return
    if args.direction == "bridgein":
        depth = args.async_depth if args.async_depth > 0 else 4
        test_multi_in_async(args.seconds, args.chunk_size, args.timeout_ms, depth,
                            [EP_BRIDGE_IN, EP_BRIDGE_IN1], INTERFACE_BRIDGE)
        return
    if args.direction == "bridgein1":
        depth = args.async_depth if args.async_depth > 0 else 4
        test_multi_in_async(args.seconds, args.chunk_size, args.timeout_ms, depth,
                            [EP_BRIDGE_IN], INTERFACE_BRIDGE)
        return
    if args.direction in ("lain", "multiin", "triplein"):
        depth = args.async_depth if args.async_depth > 0 else 4
        test_multi_in_async(args.seconds, args.chunk_size, args.timeout_ms, depth,
                            [EP_LA_IN0, EP_LA_IN1], INTERFACE_LA)
        return
    if args.direction == "allin":
        depth = args.async_depth if args.async_depth > 0 else 4
        test_multi_in_async(args.seconds, args.chunk_size, args.timeout_ms, depth,
                            [EP_IN, EP_BRIDGE_IN, EP_BRIDGE_IN1, EP_LA_IN0, EP_LA_IN1], None)
        return
    if args.direction in ("out", "dapout"):
        test_out_ep(INTERFACE_DAP, EP_OUT, "PC -> P4 DAP bulk OUT", args.seconds,
                    args.chunk_size, args.timeout_ms)
        return
    if args.direction == "bridgeout":
        depth = args.async_depth if args.async_depth > 0 else 4
        test_multi_out_async(args.seconds, args.chunk_size, args.timeout_ms, depth,
                             [EP_BRIDGE_OUT, EP_BRIDGE_OUT1], INTERFACE_BRIDGE)
        return
    if args.direction == "bridgeout1":
        test_out_ep(INTERFACE_BRIDGE, EP_BRIDGE_OUT, "PC -> P4 bridge bulk OUT",
                    args.seconds, args.chunk_size, args.timeout_ms)
        return
    if args.direction == "laout":
        test_out_ep(INTERFACE_LA, EP_LA_OUT, "PC -> P4 LA control bulk OUT",
                    args.seconds, args.chunk_size, args.timeout_ms)
        return
    if args.direction == "boot-rom":
        dev = find_device(INTERFACE_LA, claim=False, configure=False)
        ctrl_boot_rom_ep0(dev)
        print("EP0 boot-rom command accepted; device should re-enumerate as ESP32-P4 ROM loader")
        return

    dev = find_device()
    if args.direction == "swd-status":
        print(ctrl_swd_status(dev))
    elif args.direction == "swd-mode":
        if args.mode not in SWD_IO_MODES:
            raise SystemExit(f"swd-mode requires --mode one of {', '.join(sorted(SWD_IO_MODES))}")
        ctrl_set_swd_io_mode(dev, SWD_IO_MODES[args.mode], args.clock_khz)
        print(ctrl_swd_status(dev))
    elif args.direction == "swd-spi":
        ctrl_set_swd_spi_accel(dev, True, args.clock_khz)
        print(ctrl_swd_status(dev))
    elif args.direction == "swd-delay":
        ctrl_set_swd_delay(dev, args.selector, args.delay)
        print(ctrl_swd_delay(dev))
    elif args.direction == "boot-rom":
        dap_vendor_boot_rom(dev, args.timeout_ms)
    elif args.direction == "trace-clear":
        dap_trace_clear(dev, args.timeout_ms)
        print("trace cleared")
    elif args.direction == "trace-enable-idcode-once":
        dap_trace_enable_idcode_once(dev, args.timeout_ms)
        print("trace armed for one DP IDCODE read")
    elif args.direction == "trace-disable":
        dap_trace_disable(dev, args.timeout_ms)
        print("trace disabled")
    elif args.direction == "trace-info":
        print(dap_trace_info(dev, args.timeout_ms))
    elif args.direction == "trace-read":
        data = dap_trace_read(dev, args.offset, args.length, args.timeout_ms)
        sys.stdout.buffer.write(data)
    elif args.direction == "swd-trace-idcode":
        swd_trace_idcode(dev, args)
    elif args.direction == "swd-bench-transfer":
        swd_bench_transfer(dev, args)
    elif args.direction == "swd-bench-transfer-generic":
        swd_bench_transfer_generic(dev, args)
    elif args.direction == "swd-mem-bench":
        swd_mem_bench(dev, args)
    elif args.direction == "swd-mem-block":
        swd_mem_block(dev, args)
    elif args.direction == "swd-mem-raw-block":
        swd_mem_block(dev, args, raw=True)
    elif args.direction == "in":
        test_in(dev, args.seconds, args.chunk_size, args.timeout_ms)
    elif args.direction == "echo":
        test_echo(dev, args.seconds, min(args.chunk_size, 65536), args.timeout_ms)
    else:
        print(ctrl_stats(dev))

    usb.util.release_interface(dev, INTERFACE_DAP)


if __name__ == "__main__":
    try:
        main()
    except usb.core.USBError as exc:
        print(f"USB error: {exc}", file=sys.stderr)
        print("On Windows, close any other process using the CMSIS-DAP v2 WinUSB interface.", file=sys.stderr)
        raise
