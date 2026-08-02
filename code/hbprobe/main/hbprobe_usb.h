#pragma once

#include <stdint.h>

#define HBPROBE_USB_VID 0x0D28
#define HBPROBE_USB_PID 0x0205

#define HBPROBE_BULK_EP_OUT 0x01
#define HBPROBE_BULK_EP_IN  0x81

#define HBPROBE_BRIDGE_EP_OUT  0x02
#define HBPROBE_BRIDGE_EP_IN   0x82
#define HBPROBE_BRIDGE_EP_OUT1 0x07
#define HBPROBE_BRIDGE_EP_IN1  0x87

#define HBPROBE_LA_EP_OUT 0x03

#define HBPROBE_CDC_EP_NOTIF 0x83
#define HBPROBE_CDC_EP_OUT   0x04
#define HBPROBE_CDC_EP_IN    0x84

#define HBPROBE_LA_EP_IN0 0x85
#define HBPROBE_LA_EP_IN1 0x86
// The camera-only UVC experiment keeps both video pipes on low endpoint numbers.
#define HBPROBE_UVC_EP_IN 0x86
#define HBPROBE_UVC_PREVIEW_EP_IN 0x81
#define HBPROBE_UVC_H264_EP_IN    0x82

#define HBPROBE_REQ_SET_MODE  0x01
#define HBPROBE_REQ_RESET     0x02
#define HBPROBE_REQ_GET_STATS 0x03
#define HBPROBE_REQ_SET_CDC_MODE 0x04
#define HBPROBE_REQ_SET_SWO_SYNTHETIC 0x05
#define HBPROBE_REQ_SET_SWO_RX_BACKEND 0x06
#define HBPROBE_REQ_SET_SWD_SPI_ACCEL 0x07
#define HBPROBE_REQ_SET_DAP_PROFILE 0x08
#define HBPROBE_REQ_GET_SWD_SPI_STATUS 0x09
#define HBPROBE_REQ_SET_SWD_IO_MODE 0x0A
#define HBPROBE_REQ_SET_SWD_DELAY 0x0B
#define HBPROBE_REQ_GET_SWD_DELAY 0x0C
#define HBPROBE_REQ_GET_DAP_QUEUE_STATUS 0x0D
#define HBPROBE_REQ_GPIO_TOGGLE_BENCH 0x0E
#define HBPROBE_REQ_GPIO_PIN_TEST 0x0F
#define HBPROBE_REQ_GPIO_PIN_READ 0x10
#define HBPROBE_REQ_BOOT_ROM_EP0 0x11
#define HBPROBE_REQ_USB_DEBUG_STATUS 0x12
#define HBPROBE_REQ_PSRAM_BENCH 0x13
#define HBPROBE_REQ_PSRAM_REG_DUMP 0x14
#define HBPROBE_REQ_PSRAM_BENCH_CONFIG 0x15
#define HBPROBE_REQ_PSRAM_DMA_RING_BENCH 0x16
#define HBPROBE_REQ_PSRAM_DMA2D_BENCH 0x17
#define HBPROBE_REQ_DEDIC_IO_BENCH 0x18
#define HBPROBE_REQ_DEDIC_IO_ALIGN_BENCH 0x19
#define HBPROBE_REQ_GET_DAP_PROFILE_STATUS 0x1A
#define HBPROBE_REQ_LA_START   0x30
#define HBPROBE_REQ_LA_STOP    0x31
#define HBPROBE_REQ_LA_STATUS  0x32
#define HBPROBE_REQ_LA_RESET   0x33
#define HBPROBE_REQ_LA_DEBUG_CAPTURE_START 0x34
#define HBPROBE_REQ_LA_DEBUG_CAPTURE_CLEAR 0x35
#define HBPROBE_REQ_LA_DEBUG_CAPTURE_INFO  0x36
#define HBPROBE_REQ_LA_DEBUG_CAPTURE_READ  0x37
#define HBPROBE_REQ_LA_LOOPBACK_SET        0x38
#define HBPROBE_REQ_LA_LOOPBACK_INFO       0x39
#define HBPROBE_REQ_LA_PATTERN_START       0x3A
#define HBPROBE_REQ_LA_PATTERN_STOP        0x3B
#define HBPROBE_REQ_LA_PATTERN_INFO        0x3C
#define HBPROBE_REQ_LA_PACK_BENCH          0x3D
#define HBPROBE_REQ_LA_BENCH_RX_COUNT_START  0x3E
#define HBPROBE_REQ_LA_BENCH_RX_MEMCPY_START 0x3F
#define HBPROBE_REQ_LA_BENCH_RX_STOP         0x40
#define HBPROBE_REQ_LA_RAW_MEM_SET_BUFFER    0x41
#define HBPROBE_REQ_LA_RAW_MEM_COUNT_START   0x42
#define HBPROBE_REQ_LA_RAW_MEM_COPY_START    0x43
#define HBPROBE_REQ_LA_RAW_MEM_STOP          0x44
#define HBPROBE_REQ_LA_RAW_MEM_SET_TARGET    0x45
#define HBPROBE_REQ_LA_RAW_MEM_SET_RX_BYTES  0x46
#define HBPROBE_REQ_LA_RAW_MEM_DIRECT_INTERNAL_START 0x47
#define HBPROBE_REQ_LA_RAW_MEM_DIRECT_PSRAM_START    0x48
#define HBPROBE_REQ_LA_RAW_MEM_SET_DIRECT_BUFFER     0x49
#define HBPROBE_REQ_LA_RAW_MEM_SET_SETUP_ONLY        0x4A
#define HBPROBE_REQ_LA_PATTERN_CLOCK_START           0x4B
#define HBPROBE_REQ_LA_PATTERN_CLOCK_STOP            0x4C
#define HBPROBE_REQ_LA_RAW_MEM_READ                  0x4D
#define HBPROBE_REQ_LA_GPIO_TRIGGER_START            0x4E
#define HBPROBE_REQ_LA_GPIO_TRIGGER_STOP             0x4F
#define HBPROBE_REQ_LA_GPIO_TRIGGER_SET_POST_BYTES   0x50
#define HBPROBE_REQ_LA_RAW_MEM_RELEASE               0x51
#define HBPROBE_REQ_LA_RLE_BENCH_CONFIG              0x52
#define HBPROBE_REQ_LA_RLE_BENCH                     0x53
#define HBPROBE_REQ_LA_RAW_MEM_SET_FORMAT            0x54
#define HBPROBE_REQ_LA_WORD_RLE_BENCH_CONFIG         0x55
#define HBPROBE_REQ_LA_WORD_RLE_BENCH                0x56
#define HBPROBE_REQ_LA_COMP_POLICY                   0x57
#define HBPROBE_REQ_LA_EP_IN_BENCH_CONFIG            0x58
#define HBPROBE_REQ_LA_EP_IN_BENCH_START             0x59
#define HBPROBE_REQ_LA_EP_IN_BENCH_STOP              0x5A
#define HBPROBE_REQ_LA_EP_IN_BENCH_STATUS            0x5B
#define HBPROBE_REQ_USB_DWC2_STATUS                  0x5C
#define HBPROBE_REQ_LA_PRLE_BENCH_CONFIG             0x5D
#define HBPROBE_REQ_LA_PRLE_BENCH_START              0x5E
#define HBPROBE_REQ_LA_PRLE_BENCH_STOP               0x5F
#define HBPROBE_REQ_LA_PRLE_BENCH_STATUS             0x60
#define HBPROBE_REQ_LA_HW_PATTERN_CONFIG             0x61
#define HBPROBE_REQ_LA_HW_PATTERN_START              0x62
#define HBPROBE_REQ_LA_HW_PATTERN_STOP               0x63
#define HBPROBE_REQ_LA_HW_PATTERN_INFO               0x64
#define HBPROBE_REQ_LA_PRLE_BENCH_READ               0x65
#define HBPROBE_REQ_LA_PRLE_STREAM_START             0x66
#define HBPROBE_REQ_LA_PRLE_STREAM_STOP              0x67
#define HBPROBE_REQ_LA_RAW_MEM_SET_CLOCK             0x68
#define HBPROBE_REQ_LA_PRLE_CHANNEL_MAP              0x69
#define HBPROBE_REQ_LA_PARLIO_RAW_DEBUG_CONFIG       0x6A
#define HBPROBE_REQ_LA_PARLIO_RAW_DEBUG_START        0x6B
#define HBPROBE_REQ_LA_PARLIO_RAW_DEBUG_INFO         0x6C
#define HBPROBE_REQ_LA_PARLIO_RAW_DEBUG_READ         0x6D
#define HBPROBE_REQ_LA_PARLIO_RAW_DEBUG_CLEAR        0x6E
#define HBPROBE_REQ_LA_BS_VERIFY_CONFIG              0x6F
#define HBPROBE_REQ_LA_BS_VERIFY_START               0x70
#define HBPROBE_REQ_LA_BS_VERIFY_INFO                0x71
#define HBPROBE_REQ_LA_BS_VERIFY_READ                0x72
#define HBPROBE_REQ_LA_BS_VERIFY_CLEAR               0x73
#define HBPROBE_REQ_LA_BS_STANDALONE_DEBUG_CONFIG    0x74
#define HBPROBE_REQ_LA_BS_STANDALONE_DEBUG_START     0x75
#define HBPROBE_REQ_LA_BS_STANDALONE_DEBUG_INFO      0x76
#define HBPROBE_REQ_LA_BS_STANDALONE_DEBUG_READ      0x77
#define HBPROBE_REQ_LA_BS_STANDALONE_DEBUG_CLEAR     0x78
#define HBPROBE_REQ_LA_SUBMIT_DEBUG_CONFIG           0x79
#define HBPROBE_REQ_LA_SUBMIT_DEBUG_START            0x7A
#define HBPROBE_REQ_LA_SUBMIT_DEBUG_INFO             0x7B
#define HBPROBE_REQ_LA_SUBMIT_DEBUG_READ             0x7C
#define HBPROBE_REQ_LA_SUBMIT_DEBUG_CLEAR            0x7D
#define HBPROBE_REQ_LA_CHMAJOR_BENCH_CONFIG          0x80
#define HBPROBE_REQ_LA_CHMAJOR_BENCH_START           0x81
#define HBPROBE_REQ_LA_CHMAJOR_BENCH_STATUS          0x82
#define HBPROBE_REQ_LA_CHMAJOR_BENCH_CLEAR           0x83
#define HBPROBE_REQ_FPGA_SPI_CONFIG                  0x90
#define HBPROBE_REQ_FPGA_SPI_STATUS                  0x91
#define HBPROBE_REQ_FPGA_SPI_XFER                    0x92
#define HBPROBE_REQ_FPGA_SPI_RESULT                  0x93
#define HBPROBE_REQ_FPGA_SPI_GPIO_TEST               0x94
#define HBPROBE_REQ_FPGA_SPI_GPIO_SET                0x95
#define HBPROBE_REQ_FPGA_SPI_RELEASE                 0x96
#define HBPROBE_REQ_CSI_RX_SMOKE_CONFIG              0xA0
#define HBPROBE_REQ_CSI_RX_SMOKE_START               0xA1
#define HBPROBE_REQ_CSI_RX_SMOKE_STOP                0xA2
#define HBPROBE_REQ_CSI_RX_SMOKE_STATUS              0xA3
#define HBPROBE_REQ_CSI_RX_SMOKE_PHY_DEBUG           0xA4
#define HBPROBE_REQ_CSI_RX_EXT_CONFIG                0xA5
#define HBPROBE_REQ_CSI_RX_STRESS_START              0xA6
#define HBPROBE_REQ_CSI_RX_STRESS_STATUS             0xA7
#define HBPROBE_REQ_CSI_CAPTURE_CONFIG               0xA8
#define HBPROBE_REQ_CSI_CAPTURE_START                0xA9
#define HBPROBE_REQ_CSI_CAPTURE_STOP                 0xAA
#define HBPROBE_REQ_CSI_CAPTURE_STATUS               0xAB
#define HBPROBE_REQ_CSI_CAPTURE_MANIFEST             0xAC
#define HBPROBE_REQ_CSI_CAPTURE_EXPORT               0xAD
#define HBPROBE_REQ_CSI_RX_STRESS_DISCARD_CLEAR       0xAE
#define HBPROBE_REQ_DSI_TX_CONFIG                    0xB0
#define HBPROBE_REQ_DSI_TX_START                     0xB1
#define HBPROBE_REQ_DSI_TX_STOP                      0xB2
#define HBPROBE_REQ_DSI_TX_STATUS                    0xB3
#define HBPROBE_REQ_DSI_TX_STATS_CLEAR               0xB4
#define HBPROBE_REQ_DSI_TX_STATS_SNAPSHOT            0xB5
#define HBPROBE_REQ_MS_OS_20  0x20

typedef enum {
    HBPROBE_MODE_IDLE = 0,
    HBPROBE_MODE_SINK = 1,
    HBPROBE_MODE_SOURCE = 2,
    HBPROBE_MODE_ECHO = 3,
} hbprobe_mode_t;

typedef enum {
    HBPROBE_CDC_MODE_UART = 0,
    HBPROBE_CDC_MODE_SINK = 1,
    HBPROBE_CDC_MODE_SOURCE = 2,
    HBPROBE_CDC_MODE_ECHO = 3,
    HBPROBE_CDC_MODE_BIDIR = 4,
} hbprobe_cdc_mode_t;

#define HBPROBE_LA_SUBMIT_DEBUG_MAX_BLOCKS 8U

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t mode;
    uint64_t rx_bytes;
    uint64_t tx_bytes;
    uint64_t rx_packets;
    uint64_t tx_packets;
    uint64_t rx_dropped;
    uint32_t usb_speed;
    uint32_t reserved;
} hbprobe_stats_t;

#define HBPROBE_STATS_MAGIC 0x48535034u

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t reserved;
    uint32_t mounted;
    uint32_t suspended;
    uint32_t ready;
    uint32_t speed;
    uint32_t vendor_open_mask;
    uint32_t reset_count;
    uint32_t open_calls;
    uint32_t open_failures;
    uint32_t dap_open_calls;
    uint32_t bridge_open_calls;
    uint32_t la_open_calls;
    uint32_t last_open_itf;
    uint32_t last_open_num_eps;
    uint32_t last_open_return_len;
    uint32_t last_open_failed_ep;
    uint32_t opened_out_ep_mask;
    uint32_t opened_in_ep_mask;
} hbprobe_usb_debug_status_t;

#define HBPROBE_USB_DEBUG_STATUS_MAGIC 0x48425547u

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t reserved;
    uint32_t initialized;
    int32_t last_error;
    uint32_t clock_hz;
    uint32_t mode;
    uint32_t transfer_count;
    uint32_t tx_bytes;
    uint32_t rx_bytes;
    uint32_t irq_level;
    uint32_t max_transfer_bytes;
    uint32_t last_tx_len;
    uint32_t last_rx_len;
    uint32_t host_id;
    uint32_t cs_gpio;
    uint32_t sck_gpio;
    uint32_t mosi_gpio;
    uint32_t miso_gpio;
    uint32_t irq_gpio;
    uint32_t bus_ready;
    uint32_t pin_levels;
    uint32_t last_pre_levels;
    uint32_t last_post_levels;
    uint32_t gpio_test_count;
    uint32_t gpio_test_cycles;
    uint32_t gpio_test_last_levels;
    uint32_t reserved2;
} hbprobe_fpga_spi_status_t;

#define HBPROBE_FPGA_SPI_STATUS_MAGIC 0x46535049u
#define HBPROBE_FPGA_SPI_STATUS_VERSION 2U
#define HBPROBE_FPGA_SPI_MAX_XFER_BYTES 64U
#define HBPROBE_FPGA_SPI_STATUS_CAP_MASK       0x000000ffu
#define HBPROBE_FPGA_SPI_STATUS_RECOVERY_SHIFT 8U
#define HBPROBE_FPGA_SPI_STATUS_TIMEOUT_SHIFT  16U
#define HBPROBE_FPGA_SPI_STATUS_REJECT_SHIFT   24U
#define HBPROBE_FPGA_SPI_XFER_F_KIND_MASK        0x0000000fu
#define HBPROBE_FPGA_SPI_XFER_F_RAW              0x00000000u
#define HBPROBE_FPGA_SPI_XFER_F_QSPI_QUAD_WRITE  0x00000001u
#define HBPROBE_FPGA_SPI_XFER_F_QSPI_QUAD_READ   0x00000002u
#define HBPROBE_FPGA_SPI_XFER_F_SPI_WRITE        0x00000003u
#define HBPROBE_FPGA_SPI_XFER_F_SPI_READ         0x00000004u

typedef struct __attribute__((packed)) {
    uint16_t tx_len;
    uint16_t rx_len;
    uint32_t flags;
    uint8_t data[HBPROBE_FPGA_SPI_MAX_XFER_BYTES];
} hbprobe_fpga_spi_xfer_request_t;

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t reserved;
    uint32_t tx_len;
    uint32_t rx_len;
    int32_t error;
    uint32_t irq_level;
    uint32_t transfer_count;
    uint8_t data[HBPROBE_FPGA_SPI_MAX_XFER_BYTES];
} hbprobe_fpga_spi_xfer_result_t;

#define HBPROBE_FPGA_SPI_RESULT_MAGIC 0x46535052u

typedef enum {
    HBPROBE_DSI_TX_MODE_RAW_INCREMENT = 0,
    HBPROBE_DSI_TX_MODE_PRBS31 = 1,
    HBPROBE_DSI_TX_MODE_BER_VERTICAL = 2,
    HBPROBE_DSI_TX_MODE_RAW_TRACE = 3,
} hbprobe_dsi_tx_mode_t;

typedef enum {
    HBPROBE_DSI_TX_STATE_OFF = 0,
    HBPROBE_DSI_TX_STATE_STARTING = 1,
    HBPROBE_DSI_TX_STATE_RUNNING = 2,
    HBPROBE_DSI_TX_STATE_STOPPING = 3,
    HBPROBE_DSI_TX_STATE_ERROR = 4,
} hbprobe_dsi_tx_state_t;

typedef enum {
    HBPROBE_DSI_COUNTER_SYS50_CYCLES = 0,
    HBPROBE_DSI_COUNTER_BYTECLK_EDGES,
    HBPROBE_DSI_COUNTER_SOT,
    HBPROBE_DSI_COUNTER_TARGET_PACKETS,
    HBPROBE_DSI_COUNTER_DSI_PAYLOAD_BYTES,
    HBPROBE_DSI_COUNTER_GOOD_USER_BYTES,
    HBPROBE_DSI_COUNTER_CRC16_FAIL,
    HBPROBE_DSI_COUNTER_CRC32C_FAIL,
    HBPROBE_DSI_COUNTER_BIT_ERRORS,
    HBPROBE_DSI_COUNTER_BITS_CHECKED,
    HBPROBE_DSI_COUNTER_SEQ_ERRORS,
    HBPROBE_DSI_COUNTER_PROTOCOL_ERRORS,
    HBPROBE_DSI_COUNTER_COUNT,
} hbprobe_dsi_counter_t;

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t size;
    uint32_t mode;
    uint32_t lane_mbps;
    uint32_t pclk_khz;
    uint32_t h_active;
    uint32_t v_active;
} hbprobe_dsi_tx_config_t;

#define HBPROBE_DSI_TX_CONFIG_MAGIC   0x44534943u
#define HBPROBE_DSI_TX_CONFIG_VERSION 1U

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t state;
    uint32_t enabled;
    uint32_t active;
    int32_t last_error;
    uint32_t mode;
    uint32_t lane_mbps;
    uint32_t pclk_khz;
    uint32_t actual_pclk_hz;
    uint32_t h_active;
    uint32_t v_active;
    uint32_t frame_bytes;
    uint32_t start_count;
    uint32_t stop_count;
    uint32_t ldo_acquired;
    uint32_t ldo_channel;
    uint32_t ldo_voltage_mv;
    uint32_t fpga_id;
    uint32_t fpga_version;
    uint32_t fpga_status;
    uint32_t fpga_lp;
    uint32_t fpga_term;
    uint32_t dsi_host_version;
    uint32_t dsi_host_int_st0;
    uint32_t dsi_host_int_st1;
    uint32_t dsi_bridge_int_raw;
    uint32_t dsi_bridge_int_st;
} hbprobe_dsi_tx_status_t;

#define HBPROBE_DSI_TX_STATUS_MAGIC   0x44534954u
#define HBPROBE_DSI_TX_STATUS_VERSION 1U

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t counter_count;
    uint8_t fpga_version;
    uint8_t fpga_status;
    uint16_t reserved;
    int32_t error;
    uint64_t value[HBPROBE_DSI_COUNTER_COUNT];
} hbprobe_dsi_tx_stats_t;

#define HBPROBE_DSI_TX_STATS_MAGIC   0x44534953u
#define HBPROBE_DSI_TX_STATS_VERSION 1U

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t state;
    uint32_t enabled;
    uint32_t active;
    int32_t last_error;
    uint32_t ctlr_id;
    uint32_t lane_bit_rate_mbps;
    uint32_t data_lane_num;
    uint32_t h_res;
    uint32_t v_res;
    uint32_t frame_bytes;
    uint32_t timeout_ms;
    uint32_t queue_items;
    uint32_t start_count;
    uint32_t stop_count;
    uint32_t completed_count;
    uint32_t timeout_count;
    uint32_t error_count;
    uint32_t new_trans_count;
    uint32_t trans_done_count;
    uint32_t last_received_size;
    uint32_t checksum;
    uint32_t first_word;
    uint32_t elapsed_us;
    uint32_t ldo_acquired;
    uint32_t ldo_channel;
    uint32_t ldo_voltage_mv;
    uint32_t alloc_bytes;
    uint32_t psram_free_bytes;
    uint32_t psram_largest_free_block;
    uint32_t internal_free_bytes;
    uint32_t internal_largest_free_block;
    uint32_t csi_host_version;
    uint32_t csi_host_n_lanes;
    uint32_t csi_host_phy_rx;
    uint32_t csi_host_phy_stopstate;
    uint32_t csi_host_int_st_main;
    uint32_t csi_host_int_st_phy_fatal;
    uint32_t csi_host_int_st_pkt_fatal;
    uint32_t csi_host_int_st_phy;
    uint32_t csi_host_int_st_bndry_frame_fatal;
    uint32_t csi_host_int_st_seq_frame_fatal;
    uint32_t csi_host_int_st_crc_frame_fatal;
    uint32_t csi_host_int_st_pld_crc_fatal;
    uint32_t csi_host_int_st_data_id;
    uint32_t csi_host_int_st_ecc_corrected;
    uint32_t csi_brg_csi_en;
    uint32_t csi_brg_frame_cfg;
    uint32_t csi_brg_int_raw;
    uint32_t csi_brg_int_st;
    uint32_t csi_brg_buf_flow_ctl;
    uint32_t csi_brg_dma_req_cfg;
    uint32_t csi_brg_dmablk_size;
    uint32_t csi_host_csi2_resetn;
    uint32_t csi_host_phy_shutdownz;
    uint32_t csi_host_dphy_rstz;
    uint32_t csi_host_phy_test_ctrl0;
    uint32_t csi_host_phy_test_ctrl1;
    uint32_t csi_host_phy_test44_dout;
    uint32_t csi_host_phy_test44_hsfreq;
    uint32_t csi_phy_hsfreq_trm;
    uint32_t csi_phy_hsfreq_override_valid;
    uint32_t csi_phy_hsfreq_override;
    uint32_t csi_phy_hsfreq_applied;
    uint32_t csi_brg_host_ctrl;
    uint32_t csi_brg_data_type_cfg;
    uint32_t csi_brg_endian_mode;
} hbprobe_csi_rx_smoke_status_t;

#define HBPROBE_CSI_RX_SMOKE_STATUS_MAGIC 0x43534952u

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t size;
    uint32_t lane_bit_rate_mbps;
    uint32_t data_lane_num;
    uint32_t h_res;
    uint32_t v_res;
    uint32_t stress_buffer_count;
} hbprobe_csi_rx_ext_config_t;

#define HBPROBE_CSI_RX_EXT_CONFIG_MAGIC 0x43534958u
#define HBPROBE_CSI_RX_EXT_CONFIG_VERSION 1U

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t state;
    uint32_t active;
    int32_t last_error;
    uint32_t ring_buffer_count;
    uint32_t ring_buffers_in_use;
    uint32_t ring_high_watermark;
    uint32_t last_received_size;
    uint32_t stop_requested;
    uint32_t startup_discard_clear_count;
    uint64_t completed_frames;
    uint64_t completed_bytes;
    uint64_t buffer_starvation_count;
    uint64_t dropped_frame_count;
    uint64_t elapsed_us;
    uint64_t throughput_bytes_per_sec;
    uint64_t alloc_bytes;
} hbprobe_csi_rx_stress_status_t;

#define HBPROBE_CSI_RX_STRESS_STATUS_MAGIC 0x43534953u
#define HBPROBE_CSI_RX_STRESS_STATUS_VERSION 2U

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t reserved;
    uint32_t rhport;
    uint32_t speed;
    uint32_t base_addr;
    uint32_t gsnpsid;
    uint32_t ghwcfg2;
    uint32_t ghwcfg3;
    uint32_t ghwcfg4;
    uint32_t gahbcfg;
    uint32_t gusbcfg;
    uint32_t grxfsiz;
    uint32_t gdfifocfg;
    uint32_t dieptxf0;
    uint32_t dieptxf[8];
    uint32_t dsts;
    uint32_t daint;
    uint32_t daintmsk;
    uint32_t diepmsk;
    uint32_t diepempmsk;
    uint32_t gintsts;
    uint32_t gintmsk;
    uint32_t ep5_ctl;
    uint32_t ep5_int;
    uint32_t ep5_tsiz;
    uint32_t ep5_dma;
    uint32_t ep5_dtxfsts;
    uint32_t ep6_ctl;
    uint32_t ep6_int;
    uint32_t ep6_tsiz;
    uint32_t ep6_dma;
    uint32_t ep6_dtxfsts;
} hbprobe_usb_dwc2_status_t;

#define HBPROBE_USB_DWC2_STATUS_MAGIC 0x48445532u

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t reserved;
    uint32_t buffer_bytes;
    uint32_t iterations;
    uint32_t psram_free_before;
    uint32_t psram_largest_before;
    uint32_t psram_free_after;
    uint32_t psram_largest_after;
    uint32_t internal_free_before;
    uint32_t internal_largest_before;
    uint32_t internal_chunk_bytes;
    uint32_t alloc_error;
    uint32_t checksum;
    uint32_t dma_error;
    uint32_t dma_chunk_bytes;
    uint32_t dma_psram_chunk_bytes;
    uint32_t dma_burst_size;
    uint32_t verify_error;
    uint32_t verify_checks;
    uint32_t bench_chunk_bytes;
    uint32_t dma_transfer_bytes;
    uint32_t alignment_bytes;
    uint32_t page_cross_requested;
    uint32_t src_offset_bytes;
    uint32_t dst_offset_bytes;
    uint32_t src_addr_low;
    uint32_t dst_addr_low;
    uint32_t src_cross_2k_count;
    uint32_t dst_cross_2k_count;
    uint32_t transfer_count;
    uint32_t dma_outstanding;
    uint32_t dma_async_error;
    uint32_t dma_async_submit_count;
    uint32_t dma_async_complete_count;
    uint32_t dma_async_max_inflight;
    uint32_t axi_dma_misc_conf;
    uint32_t axi_dma_weight_en;
    uint32_t axi_dma_arb_timeout;
    uint32_t axi_dma_in_conf0_ch0;
    uint32_t axi_dma_in_conf0_ch1;
    uint32_t axi_dma_in_conf0_ch2;
    uint32_t axi_dma_out_conf0_ch0;
    uint32_t axi_dma_out_conf0_ch1;
    uint32_t axi_dma_out_conf0_ch2;
    uint32_t axi_dma_in_pri_ch0;
    uint32_t axi_dma_in_pri_ch1;
    uint32_t axi_dma_in_pri_ch2;
    uint32_t axi_dma_out_pri_ch0;
    uint32_t axi_dma_out_pri_ch1;
    uint32_t axi_dma_out_pri_ch2;
    uint32_t hp_system_core_bus_cache;
    uint64_t write32_us;
    uint64_t write32_bytes;
    uint64_t read32_us;
    uint64_t read32_bytes;
    uint64_t memset_us;
    uint64_t memset_bytes;
    uint64_t memcpy_psram_to_internal_us;
    uint64_t memcpy_psram_to_internal_bytes;
    uint64_t memcpy_internal_to_psram_us;
    uint64_t memcpy_internal_to_psram_bytes;
    uint64_t memcpy_psram_to_psram_us;
    uint64_t memcpy_psram_to_psram_bytes;
    uint64_t dma_psram_to_internal_us;
    uint64_t dma_psram_to_internal_bytes;
    uint64_t dma_internal_to_psram_us;
    uint64_t dma_internal_to_psram_bytes;
    uint64_t dma_psram_to_psram_us;
    uint64_t dma_psram_to_psram_bytes;
    uint64_t memcpy_internal_to_internal_us;
    uint64_t memcpy_internal_to_internal_bytes;
    uint64_t dma_internal_to_internal_us;
    uint64_t dma_internal_to_internal_bytes;
    uint64_t dma_async_psram_to_psram_us;
    uint64_t dma_async_psram_to_psram_bytes;
} hbprobe_psram_bench_result_t;

#define HBPROBE_PSRAM_BENCH_MAGIC 0x48504250u

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t direction;
    uint32_t buffer_bytes;
    uint32_t iterations;
    uint32_t descriptor_payload_bytes;
    uint32_t data_burst_bytes;
    uint32_t descriptor_burst_enabled;
    uint32_t link_items_in_psram;
    uint32_t priority;
    uint32_t weight;
    uint32_t setup_error;
    uint32_t dma_error;
    uint32_t alloc_error;
    uint32_t verify_error;
    uint32_t verify_checks;
    uint32_t tx_node_count;
    uint32_t rx_node_count;
    uint32_t tx_int_alignment;
    uint32_t tx_ext_alignment;
    uint32_t rx_int_alignment;
    uint32_t rx_ext_alignment;
    uint32_t internal_chunk_bytes;
    uint32_t psram_free_before;
    uint32_t psram_largest_before;
    uint32_t psram_free_after;
    uint32_t psram_largest_after;
    uint32_t internal_free_before;
    uint32_t internal_largest_before;
    uint32_t src_addr_low;
    uint32_t dst_addr_low;
    uint32_t completed;
    uint32_t timeout;
    uint32_t axi_dma_misc_conf;
    uint32_t axi_dma_weight_en;
    uint32_t axi_dma_arb_timeout;
    uint32_t axi_dma_in_conf0_ch0;
    uint32_t axi_dma_out_conf0_ch0;
    uint32_t axi_dma_in_pri_ch0;
    uint32_t axi_dma_out_pri_ch0;
    uint32_t hp_system_tcm_ram_wrr_config;
    uint64_t setup_us;
    uint64_t pre_sync_us;
    uint64_t active_us;
    uint64_t post_sync_us;
    uint64_t verify_us;
    uint64_t bytes;
    uint64_t external_payload_bytes;
} hbprobe_psram_dma_ring_bench_result_t;

#define HBPROBE_PSRAM_DMA_RING_BENCH_MAGIC 0x48504452u
#define HBPROBE_PSRAM_DMA2D_BENCH_MAGIC 0x48504432u

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t reserved;
    uint32_t sdk_cpu_mhz;
    uint32_t sdk_spiram_enabled;
    uint32_t sdk_spiram_mode_hex;
    uint32_t sdk_spiram_use_8line;
    uint32_t sdk_spiram_speed_mhz;
    uint32_t sdk_flash_freq_mhz;
    uint32_t sdk_flashmode_dio;
    uint32_t sdk_flashmode_qio;
    uint32_t sdk_cache_l2_size;
    uint32_t sdk_cache_line_size;
    uint32_t runtime_cpu_hz;
    uint32_t runtime_xtal_hz;
    uint32_t runtime_apb_hz;
    uint32_t runtime_cpll_hz;
    uint32_t runtime_spll_hz;
    uint32_t runtime_mpll_hz;
    uint32_t hp_peri_clk_ctrl00;
    uint32_t hp_soc_clk_ctrl0;
    uint32_t hp_root_clk_ctrl0;
    uint32_t hp_root_clk_ctrl1;
    uint32_t hp_cpu_clk_status0;
    uint32_t psram_clk_src_sel;
    uint32_t psram_core_div_reg;
    uint32_t psram_core_div;
    uint32_t psram_src_hz;
    uint32_t psram_core_hz;
    uint32_t mspi2_sram_clk_reg;
    uint32_t mspi2_bus_div;
    uint32_t mspi2_bus_hz;
    uint32_t mspi3_clock_reg;
    uint32_t mspi3_bus_div;
    uint32_t mspi3_bus_hz;
    uint32_t mspi2_cache_sctrl;
    uint32_t mspi2_sram_cmd;
    uint32_t mspi2_sram_drd_cmd;
    uint32_t mspi2_sram_dwr_cmd;
    uint32_t mspi2_smem_ddr;
    uint32_t mspi2_ctrl1;
    uint32_t mspi2_cache_fctrl;
    uint32_t mspi2_smem_ac;
    uint32_t mspi2_timing_cali;
    uint32_t mspi2_smem_timing_cali;
    uint32_t mspi2_int_st;
    uint32_t psram_axi_req_en;
    uint32_t psram_ar_splice_en;
    uint32_t psram_aw_splice_en;
    uint32_t psram_ddr_en;
    uint32_t psram_oct_cmd_addr_en;
    uint32_t psram_hex_data_en;
    uint32_t psram_rd_dummy_cycles;
    uint32_t psram_wr_dummy_cycles;
    uint32_t psram_addr_bits;
    uint32_t psram_rd_cmd_bits;
    uint32_t psram_wr_cmd_bits;
    uint32_t psram_rd_cmd_value;
    uint32_t psram_wr_cmd_value;
    uint32_t psram_error_int_bits;
    uint32_t flash_clk_src_sel;
    uint32_t flash_core_div_reg;
    uint32_t flash_core_div;
    uint32_t flash_src_hz;
    uint32_t flash_core_hz;
    uint32_t flash_clock_reg;
    uint32_t flash_bus_div;
    uint32_t flash_bus_hz;
    uint32_t flash_ctrl_reg;
    uint32_t flash_mode_bits;
} hbprobe_psram_reg_dump_t;

#define HBPROBE_PSRAM_REG_DUMP_MAGIC 0x48505244u

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t state;
    uint32_t sample_rate_hz;
    uint32_t channel_mask;
    uint32_t raw_block_size;
    uint32_t comp_block_size;
    uint32_t comp_block_count;
    uint64_t raw_bytes;
    uint64_t compressed_bytes;
    uint64_t usb_bytes;
    uint32_t frames;
    uint32_t rx_overflow;
    uint32_t comp_overflow;
    uint32_t usb_overflow;
    uint32_t active;
    uint32_t usb_open;
    uint32_t usb_inflight;
    uint32_t last_error;
    uint32_t la_start_stage;
    uint32_t la_start_error;
    uint32_t la_start_error_line;
    uint32_t la_start_result;
    uint32_t psram_free_bytes;
    uint32_t psram_largest_free_block;
    uint32_t internal_free_bytes;
    uint32_t internal_largest_free_block;
    uint32_t usb_transfers;
    uint32_t usb_aggregate_frames;
    uint32_t usb_aggregate_max_frames;
    uint32_t usb_aggregate_max_bytes;
    uint32_t usb_submit_count;
    uint32_t usb_complete_count;
    uint32_t usb_stale_complete_count;
    uint32_t usb_double_free_detected;
    uint32_t usb_inflight_high_watermark;
    uint32_t partial_callback_count;
    uint32_t partial_callbacks_per_sec;
    uint32_t partial_min_bytes;
    uint32_t partial_avg_bytes;
    uint32_t partial_max_bytes;
    uint32_t raw_bytes_per_sec;
    uint32_t isr_memcpy_bytes_per_sec;
    uint32_t raw_ring_high_watermark;
    uint32_t comp_ring_high_watermark;
    uint32_t encode_max_us;
    uint32_t encode_avg_us;
    uint32_t comp_policy_current;
    uint32_t comp_raw_frame_count;
    uint32_t comp_rle_frame_count;
    uint32_t comp_auto_raw_forced_count;
    uint32_t comp_auto_rle_attempt_count;
    uint32_t comp_rle_rejected_count;
    uint32_t estimated_raw_bytes_per_sec;
    uint32_t auto_raw_safe_limit_bytes_per_sec;
    uint32_t comp_auto_raw_bandwidth_forced_count;
    uint32_t comp_auto_raw_pressure_forced_count;
    uint32_t comp_auto_raw_cooldown_count;
    uint32_t comp_rle_attempt_count;
    uint32_t comp_rle_early_abort_count;
    uint32_t raw_path_avg_us;
    uint32_t raw_path_max_us;
    uint32_t rle_path_avg_us;
    uint32_t rle_path_max_us;
    uint32_t compression_ratio_x1000;
    uint32_t rle_useful_count;
    uint32_t rle_raw_fallback_count;
    uint32_t usb_aggregate_min_frames;
    uint32_t usb_aggregate_avg_frames;
    uint32_t usb_aggregate_min_bytes;
    uint32_t usb_aggregate_avg_bytes;
    uint32_t capture_elapsed_us;
    uint32_t raw_pack_impl;
    uint32_t raw_pack_validated;
    uint32_t raw_direct_pack_count;
    uint32_t raw_direct_pack_avg_us;
    uint32_t raw_direct_pack_max_us;
    uint32_t raw_lut_pack_count;
    uint32_t raw_lut_pack_avg_us;
    uint32_t raw_lut_pack_max_us;
    uint64_t partial_bytes_total;
    uint64_t isr_memcpy_bytes_total;
    uint32_t bench_mode;
    uint32_t partial_bytes_per_sec;
    uint32_t benchmark_raw_overflow;
    uint32_t callback_avg_us;
    uint32_t callback_max_us;
    uint32_t raw_mem_bench_mode;
    uint32_t raw_mem_target_sample_rate_hz;
    uint64_t raw_mem_bytes_expected;
    uint64_t raw_mem_bytes_captured;
    uint32_t raw_mem_bytes_per_sec;
    uint32_t raw_mem_buffer_bytes;
    uint32_t raw_mem_buffer_overflow;
    uint64_t raw_mem_copy_bytes_total;
    uint32_t raw_mem_copy_bytes_per_sec;
    uint32_t raw_mem_checksum;
    uint64_t raw_mem_target_bytes;
    uint32_t raw_mem_auto_stop;
    uint32_t raw_mem_auto_stop_reason;
    uint32_t raw_mem_late_callbacks_after_full;
    uint32_t raw_mem_stop_requested_from_isr;
    uint32_t raw_mem_stop_completed_by_task;
    uint32_t raw_mem_capture_done;
    uint32_t raw_mem_capture_duration_us;
    uint32_t raw_mem_effective_bytes_per_sec;
    uint32_t raw_mem_rx_bytes;
    uint32_t raw_mem_direct_mode;
    uint32_t raw_mem_indirect_mount;
    uint32_t raw_mem_payload_addr;
    uint32_t raw_mem_payload_size;
    uint32_t raw_mem_payload_caps;
    uint32_t raw_mem_edata_addr_min;
    uint32_t raw_mem_edata_addr_max;
    uint32_t raw_mem_edata_out_of_range_count;
    uint32_t raw_mem_descriptor_wrap_count;
    uint64_t raw_mem_bytes_observed;
    uint32_t raw_mem_setup_stage;
    uint32_t raw_mem_setup_error;
    uint32_t raw_mem_setup_error_line;
    uint32_t raw_mem_payload_alloc_ok;
    uint32_t raw_mem_psram_free_before;
    uint32_t raw_mem_psram_largest_before;
    uint32_t raw_mem_psram_free_after_alloc;
    uint32_t raw_mem_psram_largest_after_alloc;
    uint32_t raw_mem_receive_call_entered;
    uint32_t raw_mem_receive_call_result;
    uint32_t raw_mem_first_callback_seen;
    uint32_t raw_mem_est_descriptor_count;
    uint32_t raw_mem_est_descriptor_max_len;
    uint64_t raw_mem_start_call_us;
    uint64_t raw_mem_first_callback_us;
    uint64_t raw_mem_last_callback_us;
    uint64_t raw_mem_stop_request_us;
    uint64_t raw_mem_stop_done_us;
    uint64_t raw_mem_bytes_at_first_callback;
    uint64_t raw_mem_bytes_at_last_callback;
    uint64_t raw_mem_theoretical_bytes_per_sec;
    uint64_t raw_mem_callback_window_bytes_per_sec;
    uint64_t raw_mem_start_to_stop_request_bytes_per_sec;
    uint64_t raw_mem_start_to_done_bytes_per_sec;
    uint32_t gpio_trigger_enabled;
    uint32_t gpio_trigger_mode;
    uint32_t gpio_trigger_same_pad;
    uint32_t gpio_trigger_channel;
    uint32_t gpio_trigger_gpio;
    uint32_t gpio_trigger_edge;
    uint32_t gpio_trigger_count;
    uint64_t gpio_trigger_first_us;
    uint64_t gpio_trigger_last_us;
    uint32_t gpio_trigger_oneshot_disabled;
    uint64_t gpio_trigger_bytes_snapshot;
    uint32_t gpio_trigger_descriptor_wrap_snapshot;
    uint32_t gpio_trigger_task_notified;
    uint32_t gpio_trigger_stop_requested;
    uint32_t gpio_trigger_stop_completed;
    uint64_t gpio_trigger_latency_arm_to_isr_us;
    uint64_t gpio_trigger_latency_isr_to_task_us;
    uint32_t gpio_trigger_debug_toggle_gpio;
    uint32_t gpio_trigger_error;
    uint64_t gpio_trigger_arm_us;
    uint64_t gpio_trigger_isr_us;
    uint64_t gpio_trigger_task_us;
    uint64_t gpio_trigger_stop_request_us;
    uint64_t gpio_trigger_stop_done_us;
    uint32_t word_rle_frame_count;
    uint32_t word_rle_last_rle_mask;
    uint32_t word_rle_last_raw_mask;
    uint32_t word_rle_fallback_count;
    uint32_t word_rle_worker_timeout_count;
    uint32_t word_rle_slot_bytes;
} hbprobe_la_status_t;

#define HBPROBE_LA_STATUS_MAGIC 0x4C415348u

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t state;
    uint32_t sample_rate_hz;
    uint32_t requested_len;
    uint32_t captured_len;
    uint32_t captured;
    uint32_t overflow;
    uint32_t last_error;
} hbprobe_la_debug_capture_info_t;

#define HBPROBE_LA_DEBUG_CAPTURE_MAGIC 0x4C414442u

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t state;
    uint32_t sample_rate_hz;
    uint32_t requested_blocks;
    uint32_t captured_blocks;
    uint32_t capture_bytes_per_block;
    uint32_t raw_block_bytes;
    uint32_t direct_payload_bytes;
    uint32_t direct_block_count;
    uint32_t captured_len;
    uint32_t captured;
    uint32_t overflow;
    uint32_t last_error;
    uint32_t direct_origin_valid;
    uint32_t direct_origin_offset;
    uint32_t first_sequence;
    uint32_t last_sequence;
    uint32_t first_submit_offset;
    uint32_t last_submit_offset;
    uint64_t bytes_observed;
    uint32_t partial_callback_count;
    uint32_t partial_min_bytes;
    uint32_t partial_max_bytes;
    uint32_t block_index[HBPROBE_LA_SUBMIT_DEBUG_MAX_BLOCKS];
    uint32_t sequence[HBPROBE_LA_SUBMIT_DEBUG_MAX_BLOCKS];
    uint32_t submit_offset[HBPROBE_LA_SUBMIT_DEBUG_MAX_BLOCKS];
} hbprobe_la_submit_debug_info_t;

#define HBPROBE_LA_SUBMIT_DEBUG_MAGIC 0x4C415344u

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t state;
    uint32_t sample_rate_hz;
    uint32_t requested_samples;
    uint32_t captured_samples;
    uint32_t captured_bytes;
    uint32_t done;
    uint32_t overflow;
    uint32_t stop_requested;
    uint32_t last_error;
    uint32_t rx_clk_gpio;
    uint32_t sample_edge;
    uint32_t data_width;
    uint32_t buffer_bytes;
    uint32_t bytes_observed;
    uint32_t partial_callback_count;
    uint32_t partial_min_bytes;
    uint32_t partial_max_bytes;
} hbprobe_la_parlio_raw_debug_info_t;

#define HBPROBE_LA_PARLIO_RAW_DEBUG_MAGIC 0x4C415244u

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t state;
    uint32_t sample_rate_hz;
    uint32_t requested_samples;
    uint32_t captured_samples;
    uint32_t captured_bytes;
    uint32_t done;
    uint32_t overflow;
    uint32_t stop_requested;
    uint32_t last_error;
    uint32_t rx_clk_gpio;
    uint32_t sample_edge;
    uint32_t data_width;
    uint32_t buffer_bytes;
    uint32_t bytes_observed;
    uint32_t partial_callback_count;
    uint32_t partial_min_bytes;
    uint32_t partial_max_bytes;
    uint32_t requested_enabled_mask;
    uint32_t requested_raw_mask;
    uint32_t resolved_enabled_mask;
    uint32_t resolved_raw_mask;
    uint32_t valid_logical_mask;
    uint32_t padding_logical_mask;
    uint32_t active_channels;
    uint32_t raw_pair_mask;
    uint32_t map_version;
    uint32_t map_error;
    uint8_t logical_to_physical[16];
    uint8_t physical_to_logical[16];
} hbprobe_la_bs_verify_info_t;

#define HBPROBE_LA_BS_VERIFY_MAGIC 0x4C425356u
#define HBPROBE_LA_BS_STANDALONE_DEBUG_MAGIC 0x4C425344u

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t state;
    uint32_t sample_rate_hz;
    uint32_t requested_samples;
    uint32_t captured_samples;
    uint32_t captured_bytes;
    uint32_t done;
    uint32_t overflow;
    uint32_t stop_requested;
    uint32_t last_error;
    uint32_t rx_clk_gpio;
    uint32_t sample_edge;
    uint32_t data_width;
    uint32_t buffer_bytes;
    uint32_t bytes_observed;
    uint32_t partial_callback_count;
    uint32_t partial_min_bytes;
    uint32_t partial_max_bytes;
    uint32_t compact_bytes;
    uint32_t partial_log_count;
    uint32_t partial_log_overflow;
    uint32_t requested_enabled_mask;
    uint32_t requested_raw_mask;
    uint32_t resolved_enabled_mask;
    uint32_t resolved_raw_mask;
    uint32_t valid_logical_mask;
    uint32_t padding_logical_mask;
    uint32_t active_channels;
    uint32_t raw_pair_mask;
    uint32_t map_version;
    uint32_t map_error;
    uint32_t start_order;
    uint32_t program_shape;
    uint32_t program_prefetch;
    uint32_t program_eof_on;
    uint32_t program_trailing_bits;
    uint32_t eof_bytes;
    uint32_t program_bytes;
    uint32_t bs_rx_ctrl_after_load;
    uint32_t bs_rx_state_after_load;
    uint32_t bs_rx_ctrl_after_reset;
    uint32_t bs_rx_state_after_reset;
    uint32_t bs_rx_ctrl_after_start;
    uint32_t bs_rx_state_after_start;
    uint32_t bs_rx_ctrl_last_partial;
    uint32_t bs_rx_state_last_partial;
    uint32_t bs_rx_ctrl_at_stop;
    uint32_t bs_rx_state_at_stop;
    uint32_t bs_rx_tail_bits;
    uint32_t bs_rx_eof_get_cnt_last;
    uint32_t bs_rx_eof_overload_seen;
    uint8_t logical_to_physical[16];
    uint8_t physical_to_logical[16];
} hbprobe_la_bs_standalone_debug_info_t;

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t enabled;
    uint32_t value_mask;
    uint32_t gpio0;
    uint32_t gpio1;
    uint32_t gpio2;
    uint32_t gpio3;
} hbprobe_la_loopback_info_t;

#define HBPROBE_LA_LOOPBACK_MAGIC 0x4C414C42u

typedef enum {
    HBPROBE_LA_PATTERN_OFF = 0,
    HBPROBE_LA_PATTERN_ALT_5A = 1,
    HBPROBE_LA_PATTERN_COUNTER = 2,
    HBPROBE_LA_PATTERN_WALKING = 3,
} hbprobe_la_pattern_mode_t;

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t enabled;
    uint32_t mode;
    uint32_t frequency_hz;
    uint32_t value_mask;
    uint32_t step;
    uint32_t gpio0;
    uint32_t gpio1;
    uint32_t gpio2;
    uint32_t gpio3;
    uint32_t dedicated_enabled;
    uint32_t dedicated_out_mask;
    uint32_t dedicated_out_offset;
    int32_t dedicated_init_err;
} hbprobe_la_pattern_info_t;

#define HBPROBE_LA_PATTERN_MAGIC 0x4C415054u

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint32_t version;
    uint32_t pattern;
    uint32_t iterations;
    uint32_t raw_len;
    uint32_t ref_len;
    uint32_t direct_len;
    uint32_t lut_len;
    uint32_t direct_match;
    uint32_t lut_match;
    uint32_t lut_ready;
    uint32_t selected_impl;
    uint32_t lut_memory_bytes;
    uint32_t ref_avg_us;
    uint32_t ref_max_us;
    uint32_t direct_avg_us;
    uint32_t direct_max_us;
    uint32_t lut_avg_us;
    uint32_t lut_max_us;
    uint32_t direct_speedup_x1000;
    uint32_t speedup_x1000;
    uint32_t last_error;
} hbprobe_la_pack_bench_info_t;

#define HBPROBE_LA_PACK_BENCH_MAGIC 0x4C41504Bu

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint32_t version;
    uint32_t layout;
    uint32_t scenario;
    uint32_t iterations;
    uint32_t sample_rate_hz;
    uint32_t spi_clock_hz;
    uint32_t active_channels;
    uint32_t spi_lane_count;
    uint32_t spi_burst_bytes;
    uint32_t spi_gap_bits;
    uint32_t raw_len;
    uint32_t group_bytes;
    uint32_t samples_per_group;
    uint32_t sample_count;
    uint32_t bit_scrambler_input_bytes_per_sec;
    uint32_t active_raw_payload_bytes_per_sec;
    uint32_t block_interval_us;
    uint32_t block_rate_x1000;
    uint32_t raw_frame_len;
    uint32_t rle_frame_len;
    uint32_t rle_payload_len;
    uint32_t raw_payload_len;
    uint32_t compression_ratio_x1000;
    uint32_t encoded_bytes_per_sec;
    uint32_t rle_avg_us;
    uint32_t rle_max_us;
    uint32_t psram_write_avg_us;
    uint32_t psram_write_max_us;
    uint32_t total_avg_us;
    uint32_t total_max_us;
    uint32_t realtime_margin_x1000;
    uint32_t realtime_pass;
    uint32_t psram_buffer_bytes;
    uint32_t psram_bytes_written;
    uint32_t psram_write_wraps;
    uint32_t psram_checksum;
    uint32_t internal_alloc_bytes;
    uint32_t psram_alloc_ok;
    uint32_t useful_channel_count;
    uint32_t raw_fallback_channel_count;
    uint32_t useful_channel_mask;
    uint32_t raw_fallback_channel_mask;
    uint32_t total_run_count;
    uint32_t min_channel_runs;
    uint32_t max_channel_runs;
    uint32_t ch0_cs_runs;
    uint32_t ch1_sck_runs;
    uint32_t ch2_mosi_runs;
    uint32_t ch3_miso_runs;
    uint32_t channel_raw_len;
    uint32_t generation_us;
    uint32_t last_error;
    uint32_t codec_impl;
    uint32_t entropy_sample_units;
    uint32_t entropy_raw_channel_count;
    uint32_t entropy_raw_channel_mask;
    uint32_t unit_rle_channel_count;
    uint32_t unit_rle_channel_mask;
    uint32_t unit_rle_mixed_unit_count;
    uint32_t unit_rle_transition_count;
    uint32_t entropy_estimated_runs_max;
    uint32_t entropy_estimated_runs_min;
} hbprobe_la_rle_bench_info_t;

#define HBPROBE_LA_RLE_BENCH_MAGIC 0x4C415242u

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint32_t version;
    uint32_t data_width;
    uint32_t layout;
    uint32_t word_bits;
    uint32_t iterations;
    uint32_t sample_rate_hz;
    uint32_t active_channels;
    uint32_t group_bytes;
    uint32_t samples_per_group;
    uint32_t bytes_scanned;
    uint32_t payload_size;
    uint32_t bytes_observed;
    uint32_t descriptor_wrap_count;
    uint32_t edata_out_of_range_count;
    uint32_t group_count;
    uint32_t sample_count;
    uint32_t channel_bytes;
    uint32_t word_bytes;
    uint32_t word_count_per_channel;
    uint32_t total_words;
    uint32_t all_zero_words;
    uint32_t all_one_words;
    uint32_t mixed_words;
    uint32_t word_change_count;
    uint32_t total_run_count;
    uint32_t min_channel_runs;
    uint32_t max_channel_runs;
    uint32_t ch0_runs;
    uint32_t ch1_runs;
    uint32_t ch2_runs;
    uint32_t ch3_runs;
    uint32_t rle_channel_count;
    uint32_t raw_channel_count;
    uint32_t rle_channel_mask;
    uint32_t raw_channel_mask;
    uint32_t rle_payload_len;
    uint32_t raw_payload_len;
    uint32_t compression_ratio_x1000;
    uint32_t scan_avg_us;
    uint32_t scan_max_us;
    uint32_t scan_total_us;
    uint32_t scan_bytes_per_sec;
    uint32_t internal_chunk_bytes;
    uint32_t copy_avg_us;
    uint32_t copy_max_us;
    uint32_t copy_total_us;
    uint32_t copy_bytes_per_sec;
    uint32_t rle_only_avg_us;
    uint32_t rle_only_max_us;
    uint32_t rle_only_total_us;
    uint32_t rle_only_bytes_per_sec;
    uint32_t block_interval_us;
    uint32_t realtime_margin_x1000;
    uint32_t checksum;
    uint32_t last_error;
    uint32_t word_path;
    uint32_t transform_match;
    uint32_t transform_mismatch_index;
    uint32_t transform_expected;
    uint32_t transform_actual;
    uint32_t dma2d_descriptor_count;
    uint32_t dma2d_pbyte;
    uint32_t dma2d_mb_size;
    uint32_t frame_current_avg_us;
    uint32_t frame_current_max_us;
    uint32_t frame_current_total_us;
    uint32_t frame_exact_avg_us;
    uint32_t frame_exact_max_us;
    uint32_t frame_exact_total_us;
    uint32_t frame_exact_plan_avg_us;
    uint32_t frame_exact_plan_max_us;
    uint32_t frame_exact_emit_avg_us;
    uint32_t frame_exact_emit_max_us;
    uint32_t frame_current_len;
    uint32_t frame_exact_len;
    uint32_t frame_exact_speedup_x1000;
} hbprobe_la_word_rle_bench_info_t;

#define HBPROBE_LA_WORD_RLE_BENCH_MAGIC 0x4C415752u

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t reserved;
    uint32_t active;
    uint32_t buffer_bytes;
    uint32_t block_bytes;
    uint32_t block_count;
    uint32_t synced_blocks;
    uint32_t sync_complete;
    uint32_t sync_error;
    uint32_t submit_count;
    uint32_t complete_count;
    uint32_t claim_fail_count;
    uint32_t xfer_fail_count;
    uint32_t stale_complete_count;
    uint32_t in_flight;
    uint32_t current_block;
    uint32_t ep_addr;
    uint32_t ep_count;
    uint32_t in_flight_mask;
    uint32_t last_error;
    uint32_t psram_free_before;
    uint32_t psram_largest_before;
    uint32_t psram_free_after_alloc;
    uint32_t psram_largest_after_alloc;
    uint32_t cache_sync_count;
    uint32_t cache_sync_avg_us;
    uint32_t cache_sync_max_us;
    uint32_t first_submit_us;
    uint32_t elapsed_us;
    uint32_t source_mode;
    uint32_t internal_alloc_ok;
    uint32_t reserved2;
    uint32_t ring_ready_blocks;
    uint32_t ring_free_blocks;
    uint32_t ring_syncing_blocks;
    uint32_t ring_inflight_blocks;
    uint32_t ring_wrap_count;
    uint32_t ring_resync_count;
    uint64_t bytes_submitted;
    uint64_t bytes_completed;
    uint64_t bytes_per_sec;
} hbprobe_la_ep_in_bench_info_t;

#define HBPROBE_LA_EP_IN_BENCH_MAGIC 0x4C414550u

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t reserved;
    uint32_t active;
    uint32_t done;
    uint32_t sample_rate_hz;
    uint32_t active_channels;
    uint32_t channel_mask;
    uint32_t rx_bytes;
    uint32_t raw_block_bytes;
    uint32_t raw_block_count;
    uint32_t psram_buffer_bytes;
    uint32_t psram_write_offset;
    uint32_t psram_wrap_count;
    uint32_t psram_segment_bytes;
    uint32_t psram_segment_count;
    uint32_t psram_segment_index;
    uint32_t psram_segment_offset;
    uint32_t psram_segment_advance_count;
    uint32_t psram_segment_pad_bytes;
    uint32_t direct_mode;
    uint32_t direct_payload_bytes;
    uint32_t direct_block_bytes;
    uint32_t direct_block_count;
    uint32_t direct_completed_blocks;
    uint32_t direct_encoded_blocks;
    uint32_t direct_overwrite_risk_count;
    uint32_t direct_edata_out_of_range_count;
    uint32_t direct_origin_valid;
    uint32_t direct_origin_offset;
    uint32_t direct_last_submit_offset;
    uint32_t dma2d_write_count;
    uint32_t dma2d_write_avg_us;
    uint32_t dma2d_write_max_us;
    uint32_t dma2d_last_error;
    uint32_t partial_callback_count;
    uint32_t partial_min_bytes;
    uint32_t partial_avg_bytes;
    uint32_t partial_max_bytes;
    uint32_t raw_queue_high_watermark;
    uint32_t raw_overflow;
    uint32_t encode_overflow;
    uint32_t psram_overflow;
    uint32_t late_callback_count;
    uint32_t frame_count;
    uint32_t rle_frame_count;
    uint32_t raw_frame_count;
    uint32_t last_rle_mask;
    uint32_t last_raw_mask;
    uint32_t last_frame_bytes;
    uint32_t min_frame_bytes;
    uint32_t avg_frame_bytes;
    uint32_t max_frame_bytes;
    uint32_t compression_ratio_x1000;
    uint32_t encode_avg_us;
    uint32_t encode_max_us;
    uint32_t psram_write_avg_us;
    uint32_t psram_write_max_us;
    uint32_t total_avg_us;
    uint32_t total_max_us;
    uint32_t callback_avg_us;
    uint32_t callback_max_us;
    uint32_t capture_elapsed_us;
    uint32_t stop_requested;
    uint32_t stop_completed;
    uint32_t checksum;
    uint32_t last_error;
    uint32_t internal_free_bytes;
    uint32_t internal_largest_free_block;
    uint32_t psram_free_bytes;
    uint32_t psram_largest_free_block;
    uint32_t psram_block_bytes;
    uint32_t psram_block_header_bytes;
    uint32_t psram_block_payload_bytes;
    uint32_t psram_block_count;
    uint32_t psram_block_write_index;
    uint32_t psram_block_ready_count;
    uint32_t psram_block_free_count;
    uint32_t psram_block_filling;
    uint32_t psram_block_finalized_count;
    uint32_t psram_block_header_write_count;
    uint32_t psram_block_header_error_count;
    uint32_t psram_block_frame_split_count;
    uint32_t psram_block_padding_bytes;
    uint32_t psram_block_overflow_count;
    uint32_t psram_block_last_sequence_low;
    uint32_t psram_block_last_payload_bytes;
    uint32_t psram_full_stop_requested;
    uint32_t psram_full_stop_reason;
    uint32_t psram_full_stop_threshold_blocks;
    uint32_t psram_full_stop_free_count;
    uint32_t psram_full_stop_ready_count;
    uint32_t psram_full_stop_inflight_count;
    uint32_t psram_full_stop_sequence_low;
    uint32_t psram_full_stop_block_index;
    uint32_t usb_stream_active;
    uint32_t usb_stream_ep_count;
    uint32_t usb_stream_ready_count;
    uint32_t usb_stream_inflight_count;
    uint32_t usb_stream_submit_count;
    uint32_t usb_stream_complete_count;
    uint32_t usb_stream_claim_fail_count;
    uint32_t usb_stream_xfer_fail_count;
    uint32_t usb_stream_stale_complete_count;
    uint32_t usb_stream_inflight_mask;
    uint32_t usb_stream_current_block;
    uint32_t usb_stream_block_bytes;
    uint32_t usb_stream_cache_sync_count;
    uint32_t usb_stream_cache_sync_avg_us;
    uint32_t usb_stream_cache_sync_max_us;
    uint32_t usb_stream_last_error;
    uint32_t prle_seq_ready_count;
    uint32_t prle_seq_ready_first_low;
    uint32_t prle_seq_ready_last_low;
    uint32_t prle_seq_ready_missing_count;
    uint32_t prle_seq_ready_error_count;
    uint32_t prle_seq_ready_duplicate_count;
    uint32_t prle_seq_submit_count;
    uint32_t prle_seq_submit_first_low;
    uint32_t prle_seq_submit_last_low;
    uint32_t prle_seq_submit_missing_count;
    uint32_t prle_seq_submit_error_count;
    uint32_t prle_seq_submit_duplicate_count;
    uint32_t prle_seq_complete_count;
    uint32_t prle_seq_complete_first_low;
    uint32_t prle_seq_complete_last_low;
    uint32_t prle_seq_complete_missing_count;
    uint32_t prle_seq_complete_error_count;
    uint32_t prle_seq_complete_duplicate_count;
    uint32_t usb_stream_inflight_seq0_low;
    uint32_t usb_stream_inflight_seq1_low;
    uint32_t hot_tick_cpu_hz;
    uint32_t hot_tick_ring_count;
    uint32_t hot_tick_ring_write_index;
    uint32_t hot_block_interval_us;
    uint32_t hot_isr_direct_queue_avg_us;
    uint32_t hot_isr_direct_queue_max_us;
    uint32_t hot_raw_msync_avg_us;
    uint32_t hot_raw_msync_max_us;
    uint32_t hot_pair_encode_avg_us;
    uint32_t hot_pair_encode_max_us;
    uint32_t hot_pair_local_avg_us;
    uint32_t hot_pair_local_max_us;
    uint32_t hot_pair_wait_avg_us;
    uint32_t hot_pair_wait_max_us;
    uint32_t hot_frame_compact_avg_us;
    uint32_t hot_frame_compact_max_us;
    uint32_t hot_append_avg_us;
    uint32_t hot_append_max_us;
    uint32_t hot_stage_acquire_avg_us;
    uint32_t hot_stage_acquire_max_us;
    uint32_t hot_stage_copy_avg_us;
    uint32_t hot_stage_copy_max_us;
    uint32_t hot_stage_finalize_avg_us;
    uint32_t hot_stage_finalize_max_us;
    uint32_t hot_psram_writer_avg_us;
    uint32_t hot_psram_writer_max_us;
    uint32_t hot_usb_submit_avg_us;
    uint32_t hot_usb_submit_max_us;
    uint32_t hot_total_over_interval_x1000;
    uint32_t hot_encode_over_interval_x1000;
    uint32_t hot_append_over_interval_x1000;
    uint32_t hot_pair_worker_enabled;
    uint32_t hot_pair_worker_timeout_count;
    uint32_t hot_stage_acquire_fail_count;
    uint32_t entropy_precheck_sample_words;
    uint32_t entropy_precheck_ratio_num;
    uint32_t entropy_precheck_ratio_den;
    uint32_t entropy_precheck_count;
    uint32_t entropy_precheck_raw_forced_count;
    uint32_t entropy_precheck_rle_allowed_count;
    uint32_t entropy_precheck_avg_us;
    uint32_t entropy_precheck_max_us;
    uint32_t profile_pair_rle_emit_count;
    uint32_t profile_pair_rle_emit_avg_us;
    uint32_t profile_pair_rle_emit_max_us;
    uint32_t profile_pair_rle_abort_count;
    uint32_t profile_pair_raw_emit_count;
    uint32_t profile_pair_raw_emit_avg_us;
    uint32_t profile_pair_raw_emit_max_us;
    uint32_t profile_pair_raw_entropy_count;
    uint32_t profile_group_raw_fast_count;
    uint32_t profile_compact_memmove_count;
    uint32_t profile_compact_memmove_bytes;
    uint32_t direct_block_worker_count;
    uint32_t direct_block_worker0_blocks;
    uint32_t direct_block_worker1_blocks;
    uint32_t direct_block_worker0_avg_us;
    uint32_t direct_block_worker0_max_us;
    uint32_t direct_block_worker1_avg_us;
    uint32_t direct_block_worker1_max_us;
    uint32_t direct_block_worker0_encode_avg_us;
    uint32_t direct_block_worker0_encode_max_us;
    uint32_t direct_block_worker1_encode_avg_us;
    uint32_t direct_block_worker1_encode_max_us;
    uint32_t direct_block_psram_count;
    uint32_t direct_block_psram_avg_us;
    uint32_t direct_block_psram_max_us;
    uint32_t direct_block_msync_avg_us;
    uint32_t direct_block_msync_max_us;
    uint32_t direct_block_alloc_fail_count;
    uint32_t direct_block_frame_count;
    uint32_t direct_block_worker_active_count;
    uint32_t direct_block_worker0_routed;
    uint32_t direct_block_worker1_routed;
    uint32_t direct_block_worker0_consumed;
    uint32_t direct_block_worker1_consumed;
    uint32_t direct_block_worker0_pending;
    uint32_t direct_block_worker1_pending;
    uint32_t direct_block_worker0_queue_high_watermark;
    uint32_t direct_block_worker1_queue_high_watermark;
    uint32_t cache_counter_enabled;
    uint32_t cache_counter_overflow_count;
    uint32_t cache_entropy_count;
    uint32_t cache_entropy_l1_hit;
    uint32_t cache_entropy_l1_miss;
    uint32_t cache_entropy_l2_hit;
    uint32_t cache_entropy_l2_miss;
    uint32_t cache_entropy_l2_rd;
    uint32_t cache_entropy_l2_wr;
    uint32_t cache_rle_emit_count;
    uint32_t cache_rle_emit_l1_hit;
    uint32_t cache_rle_emit_l1_miss;
    uint32_t cache_rle_emit_l2_hit;
    uint32_t cache_rle_emit_l2_miss;
    uint32_t cache_rle_emit_l2_rd;
    uint32_t cache_rle_emit_l2_wr;
    uint32_t cache_raw_emit_count;
    uint32_t cache_raw_emit_l1_hit;
    uint32_t cache_raw_emit_l1_miss;
    uint32_t cache_raw_emit_l2_hit;
    uint32_t cache_raw_emit_l2_miss;
    uint32_t cache_raw_emit_l2_rd;
    uint32_t cache_raw_emit_l2_wr;
    uint32_t cache_stage_copy_count;
    uint32_t cache_stage_copy_l1_hit;
    uint32_t cache_stage_copy_l1_miss;
    uint32_t cache_stage_copy_l2_hit;
    uint32_t cache_stage_copy_l2_miss;
    uint32_t cache_stage_copy_l2_rd;
    uint32_t cache_stage_copy_l2_wr;
    uint32_t cache_psram_writer_count;
    uint32_t cache_psram_writer_l1_hit;
    uint32_t cache_psram_writer_l1_miss;
    uint32_t cache_psram_writer_l2_hit;
    uint32_t cache_psram_writer_l2_miss;
    uint32_t cache_psram_writer_l2_rd;
    uint32_t cache_psram_writer_l2_wr;
    uint32_t cache_final_msync_count;
    uint32_t cache_final_msync_l1_hit;
    uint32_t cache_final_msync_l1_miss;
    uint32_t cache_final_msync_l2_hit;
    uint32_t cache_final_msync_l2_miss;
    uint32_t cache_final_msync_l2_rd;
    uint32_t cache_final_msync_l2_wr;
    uint32_t cache_group_raw_append_count;
    uint32_t cache_group_raw_append_l1_hit;
    uint32_t cache_group_raw_append_l1_miss;
    uint32_t cache_group_raw_append_l2_hit;
    uint32_t cache_group_raw_append_l2_miss;
    uint32_t cache_group_raw_append_l2_rd;
    uint32_t cache_group_raw_append_l2_wr;
    uint32_t pair_policy_raw_mask;
    uint32_t pair_policy_mix_mask;
    uint32_t last_entropy_raw_mask;
    uint32_t last_user_raw_mask;
    uint64_t target_bytes;
    uint64_t bytes_observed;
    uint64_t bytes_copied;
    uint64_t raw_bytes_encoded;
    uint64_t bytes_written;
    uint64_t observed_bytes_per_sec;
    uint64_t copied_bytes_per_sec;
    uint64_t encoded_bytes_per_sec;
    uint64_t written_bytes_per_sec;
    uint64_t usb_stream_bytes_submitted;
    uint64_t usb_stream_bytes_completed;
    uint64_t usb_stream_bytes_per_sec;
} hbprobe_la_prle_bench_info_t;

#define HBPROBE_LA_PRLE_BENCH_MAGIC 0x4C415052u

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t size;
    uint32_t map_version;
    uint32_t flags;
    uint32_t error;
    uint32_t requested_enabled_mask;
    uint32_t requested_raw_mask;
    uint32_t resolved_enabled_mask;
    uint32_t resolved_raw_mask;
    uint32_t valid_logical_mask;
    uint32_t padding_logical_mask;
    uint32_t active_channels;
    uint32_t raw_pair_mask;
    uint8_t logical_to_physical[16];
    uint8_t physical_to_logical[16];
} hbprobe_la_prle_channel_map_t;

#define HBPROBE_LA_PRLE_CHANNEL_MAP_MAGIC 0x504D414Cu

#define HBPROBE_LA_CHMAJOR_BENCH_MAGIC 0x43484D42u

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t state;
    uint32_t mode;
    uint32_t flags;
    uint32_t last_error;
    uint32_t block_bytes;
    uint32_t channel_count;
    uint32_t words_per_channel;
    uint32_t iterations;
    uint32_t completed_iterations;
    uint32_t pattern;
    uint32_t spi_clock_hz;
    uint32_t spi_chunk_bytes;
    uint32_t spi_queue_depth;
    uint32_t spi_result_flags;
    uint32_t spi_misc_reg;
    uint32_t spi_ctrl_reg;
    uint32_t spi_user_reg;
    uint32_t spi_user1_reg;
    uint32_t spi_user2_reg;
    uint32_t spi_ms_dlen_reg;
    uint32_t spi_cmd_bits;
    uint32_t spi_addr_bits;
    uint32_t spi_dummy_bits;
    uint32_t spi_sentinel_unchanged;
    uint32_t worker_count;
    uint32_t raw_ring_depth;
    uint32_t raw_ring_high_watermark;
    uint32_t raw_ring_overflow;
    uint32_t ospi_completed_iterations;
    uint32_t ospi_min_us;
    uint32_t ospi_avg_us;
    uint32_t ospi_max_us;
    uint32_t dma2d_write_count;
    uint32_t dma2d_write_avg_us;
    uint32_t dma2d_write_max_us;
    uint32_t total_avg_us;
    uint32_t total_max_us;
    uint32_t output_bytes_per_block;
    uint32_t raw_fallback_channels;
    uint32_t rle_channels;
    uint32_t checksum;
    uint32_t encode_min_us;
    uint32_t encode_avg_us;
    uint32_t encode_max_us;
    uint32_t fill_us;
    uint32_t mbps_x1000;
    uint64_t input_bytes;
    uint64_t output_bytes;
    uint64_t elapsed_us;
    uint64_t encode_total_us;
} hbprobe_la_chmajor_bench_info_t;

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t reserved;
    uint32_t enabled;
    uint32_t kind;
    uint32_t gpio0;
    uint32_t gpio1;
    uint32_t gpio2;
    uint32_t gpio3;
    uint32_t spi_clock_hz;
    uint32_t uart_baud;
    uint32_t tx_bytes;
    uint32_t error_count;
    uint32_t last_error;
    uint32_t task_running;
} hbprobe_la_hw_pattern_info_t;

#define HBPROBE_LA_HW_PATTERN_MAGIC 0x4C414857u

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t gpio;
    uint16_t level;
} hbprobe_gpio_pin_read_info_t;

#define HBPROBE_GPIO_PIN_READ_MAGIC 0x4750494Fu

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t mode;
    uint32_t status;
    uint32_t iterations;
    uint32_t bits;
    uint32_t cpu_hz;
    uint32_t cycles;
    uint32_t cycles_per_bit_x1000;
    uint32_t swclk_khz;
    uint32_t checksum;
    uint32_t dedicated_out_mask;
    uint32_t dedicated_in_mask;
    int32_t dedicated_init_err;
    uint32_t current_core;
    int32_t dedicated_core;
    uint32_t swclk_out_sel;
    uint32_t swdio_out_sel;
    uint32_t swclk_output_enabled;
    uint32_t swdio_output_enabled;
    uint32_t bench_gpio;
} hbprobe_dedic_io_bench_info_t;

#define HBPROBE_DEDIC_IO_BENCH_MAGIC 0x4442494Fu
