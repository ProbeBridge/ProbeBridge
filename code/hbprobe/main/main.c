#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/dedic_gpio.h"
#include "driver/uart.h"
#include "esp_async_memcpy.h"
#include "esp_attr.h"
#include "esp_cache.h"
#include "esp_check.h"
#include "esp_clk_tree.h"
#include "esp_cpu.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ldo_regulator.h"
#include "esp_memory_utils.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "esp_private/gdma.h"
#include "esp_private/gdma_link.h"
#include "esp_private/dma2d.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hal/gpio_ll.h"
#include "hal/dma2d_types.h"
#include "DAP_queue.h"
#include "DAP.h"
#include "hb_la_chmajor_bench.h"
#if HBPROBE_ENABLE_CSI_CAPTURE
#include "hbprobe_csi_capture_usb.h"
#endif
#if HBPROBE_ENABLE_CSI_RX_SMOKE
#include "hbprobe_csi_rx_smoke.h"
#endif
#if HBPROBE_ENABLE_DSI_TX
#include "hbprobe_dsi_tx.h"
#endif
#if HBPROBE_ENABLE_OV2710_DIAG
#include "hbprobe_ov2710_csi.h"
#include "hbprobe_ov2710_diag.h"
#endif
#if HBPROBE_ENABLE_UVC_H264
#include "hbprobe_uvc_h264.h"
#endif
#include "hbprobe_dap.h"
#include "hbprobe_fpga_spi.h"
#include "hbprobe_gowin_prog.h"
#include "hbprobe_la.h"
#include "hbprobe_profile.h"
#include "hbprobe_usb.h"
#include "hbprobe_usb_stream_owner.h"
#include "riscv/csr.h"
#include "riscv/interrupt.h"
#include "soc/gpio_struct.h"
#include "soc/axi_dma_struct.h"
#include "soc/dma2d_channel.h"
#include "soc/hp_sys_clkrst_reg.h"
#include "soc/hp_system_struct.h"
#include "soc/soc_caps.h"
#include "soc/rtc.h"
#include "soc/spi1_mem_s_reg.h"
#include "soc/spi_mem_c_reg.h"
#include "soc/spi_mem_s_reg.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "tusb.h"
#include "device/usbd_pvt.h"

static const char *TAG = "hbprobe";

#define DAP_ITF 2
#define BRIDGE_ITF 3
#define LA_ITF 4
#define DAP_OPEN_BIT BIT0
#define BRIDGE_OPEN_BIT BIT1
#define LA_OPEN_BIT BIT2
#define ANY_VENDOR_OPEN_BITS (DAP_OPEN_BIT | BRIDGE_OPEN_BIT | LA_OPEN_BIT)
#define USB_ITF 0
#define TX_CHUNK 32768
#define DAP_RX_CHUNK 4096
#define BRIDGE_RX_CHUNK 4096
#define LA_RX_CHUNK 1024
#define HBPROBE_TRACE_GPIO_ENABLE 0
#define HBPROBE_DWC2_FS_REG_BASE 0x50040000UL
#define HBPROBE_DWC2_HS_REG_BASE 0x50000000UL
#define TRACE_GPIO_SUBMIT GPIO_NUM_45
#define TRACE_GPIO_DONE GPIO_NUM_46
#define TRACE_GPIO_ERROR GPIO_NUM_47
#define BOARD_DEFAULT_LOW_GPIO GPIO_NUM_NC
#define TARGET_UART UART_NUM_1
#define TARGET_UART_RX_GPIO GPIO_NUM_3
#define TARGET_UART_TX_GPIO GPIO_NUM_4
#define TARGET_UART_DEFAULT_BAUD 5000000
#define CDC_CHUNK 4096
#define CACHE_SYNC_LINE_SIZE 64U
#define HBPROBE_PIN_TOGGLE_TEST 0
#define PIN_TOGGLE_SWDIO GPIO_NUM_8
#define PIN_TOGGLE_SWCLK GPIO_NUM_7
#define PIN_TOGGLE_SWO GPIO_NUM_5
#define PIN_TOGGLE_MIRROR_SWDIO GPIO_NUM_47
#define PIN_TOGGLE_MIRROR_SWCLK GPIO_NUM_48
#define PIN_TOGGLE_MIRROR_SWO GPIO_NUM_53
#define HBPROBE_PSRAM_BENCH_INTERNAL_PAIR_MAX_BYTES (256U * 1024U)
#define HBPROBE_PSRAM_BENCH_INTERNAL_PAIR_MIN_BYTES (8U * 1024U)
#define HBPROBE_PSRAM_BENCH_DMA_PSRAM_CHUNK_BYTES (1024U * 1024U)
#define HBPROBE_PSRAM_BENCH_DEFAULT_DMA_BURST_SIZE 32U
#define HBPROBE_PSRAM_BENCH_DEFAULT_CHUNK_BYTES (32U * 1024U)
#define HBPROBE_PSRAM_BENCH_DEFAULT_DMA_TRANSFER_BYTES 4095U
#define HBPROBE_PSRAM_BENCH_DEFAULT_ALIGNMENT_BYTES 64U
#define HBPROBE_PSRAM_BENCH_DEFAULT_OUTSTANDING 1U
#define HBPROBE_PSRAM_BENCH_PAGE_BYTES 2048U
#define HBPROBE_PSRAM_BENCH_VERIFY_PSRAM_TO_INTERNAL BIT(0)
#define HBPROBE_PSRAM_BENCH_VERIFY_INTERNAL_TO_PSRAM BIT(1)
#define HBPROBE_PSRAM_BENCH_VERIFY_PSRAM_TO_PSRAM BIT(2)
#define HBPROBE_PSRAM_BENCH_VERIFY_INTERNAL_TO_INTERNAL BIT(3)
#define HBPROBE_PSRAM_DMA_RING_DEFAULT_DESCRIPTOR_BYTES 32768U
#define HBPROBE_PSRAM_DMA_RING_DEFAULT_BURST_BYTES 128U
#define HBPROBE_PSRAM_DMA_RING_DEFAULT_PRIORITY 5U
#define HBPROBE_PSRAM_DMA_RING_DEFAULT_WEIGHT 0U
#define HBPROBE_PSRAM_DMA_RING_TIMEOUT_MS 5000U
#define HBPROBE_PSRAM_DMA_RING_MAX_INTERNAL_CHUNK_BYTES (128U * 1024U)
#define HBPROBE_PSRAM_DMA_RING_MIN_INTERNAL_CHUNK_BYTES (4U * 1024U)
#define HBPROBE_PSRAM_DMA_RING_DIRECTION_PSRAM_TO_PSRAM 0U
#define HBPROBE_PSRAM_DMA_RING_DIRECTION_INTERNAL_TO_PSRAM 1U
#define HBPROBE_PSRAM_DMA_RING_DIRECTION_PSRAM_TO_INTERNAL 2U
#define HBPROBE_ENABLE_PSRAM_BENCHMARKS 0U
#define HBPROBE_ENABLE_DEDICATED_IO_BENCHMARKS 1U

const tusb_desc_device_t *hbprobe_usb_device_descriptor(void);
const tusb_desc_device_qualifier_t *hbprobe_usb_qualifier_descriptor(void);
const char **hbprobe_usb_string_descriptor(void);
int hbprobe_usb_string_descriptor_count(void);
const uint8_t *hbprobe_usb_fs_config_descriptor(void);
const uint8_t *hbprobe_usb_hs_config_descriptor(void);
const uint8_t *hbprobe_usb_ms_os_20_descriptor(void);
uint16_t hbprobe_usb_ms_os_20_descriptor_len(void);

static volatile hbprobe_mode_t s_mode = HBPROBE_MODE_IDLE;
static volatile hbprobe_cdc_mode_t s_cdc_mode = HBPROBE_CDC_MODE_UART;
static volatile uint32_t s_vendor_open_mask = 0;
static volatile uint32_t s_usb_debug_reset_count = 0;
static volatile uint32_t s_usb_debug_open_calls = 0;
static volatile uint32_t s_usb_debug_open_failures = 0;
static volatile uint32_t s_usb_debug_dap_open_calls = 0;
static volatile uint32_t s_usb_debug_bridge_open_calls = 0;
static volatile uint32_t s_usb_debug_la_open_calls = 0;
static volatile uint32_t s_usb_debug_last_open_itf;
static volatile uint32_t s_usb_debug_last_open_num_eps = 0;
static volatile uint32_t s_usb_debug_last_open_return_len = 0;
static volatile uint32_t s_usb_debug_last_open_failed_ep = 0;
static volatile uint32_t s_usb_debug_opened_out_ep_mask = 0;
static volatile uint32_t s_usb_debug_opened_in_ep_mask = 0;
static volatile uint32_t s_source_tx_inflight_ep_mask = 0;
static hbprobe_stats_t s_stats;
static uint8_t *s_tx_buf;
static uint8_t s_rx_dap_buf[DAP_RX_CHUNK] __attribute__((aligned(64)));
static uint8_t s_raw_dap_resp_buf[DAP_RX_CHUNK] __attribute__((aligned(64)));
static uint8_t s_rx_bridge_buf[BRIDGE_RX_CHUNK] __attribute__((aligned(64)));
static uint8_t s_rx_bridge1_buf[BRIDGE_RX_CHUNK] __attribute__((aligned(64)));
static uint8_t s_rx_la_buf[LA_RX_CHUNK] __attribute__((aligned(64)));
static uint8_t s_cdc_rx_buf[CDC_CHUNK] __attribute__((aligned(64)));
static uint8_t s_cdc_tx_buf[CDC_CHUNK] __attribute__((aligned(64)));
static DAP_queue s_dap_cmd_queue __attribute__((aligned(64)));
static uint8_t s_dap_req_shadow[DAP_PACKET_SIZE] __attribute__((aligned(4)));
static volatile bool s_raw_dap_response_inflight;
static uint32_t s_psram_bench_chunk_bytes = HBPROBE_PSRAM_BENCH_DEFAULT_CHUNK_BYTES;
static uint32_t s_psram_bench_dma_transfer_bytes = HBPROBE_PSRAM_BENCH_DEFAULT_DMA_TRANSFER_BYTES;
static uint32_t s_psram_bench_alignment_bytes = HBPROBE_PSRAM_BENCH_DEFAULT_ALIGNMENT_BYTES;
static uint32_t s_psram_bench_dma_outstanding = HBPROBE_PSRAM_BENCH_DEFAULT_OUTSTANDING;
static uint32_t s_psram_bench_dma_burst_size = HBPROBE_PSRAM_BENCH_DEFAULT_DMA_BURST_SIZE;
static bool s_psram_bench_page_cross = false;
static uint32_t s_psram_dma_ring_direction = HBPROBE_PSRAM_DMA_RING_DIRECTION_PSRAM_TO_PSRAM;
static uint32_t s_psram_dma_ring_descriptor_bytes = HBPROBE_PSRAM_DMA_RING_DEFAULT_DESCRIPTOR_BYTES;
static uint32_t s_psram_dma_ring_data_burst_bytes = HBPROBE_PSRAM_DMA_RING_DEFAULT_BURST_BYTES;
static bool s_psram_dma_ring_link_in_psram = true;
static uint32_t s_psram_dma_ring_priority = HBPROBE_PSRAM_DMA_RING_DEFAULT_PRIORITY;
static uint32_t s_psram_dma_ring_weight = HBPROBE_PSRAM_DMA_RING_DEFAULT_WEIGHT;
static volatile bool s_dap_response_idle;
static esp_ldo_channel_handle_t s_ldo_vo4;

static uint64_t hbprobe_elapsed_us(int64_t start_us, int64_t end_us)
{
    return end_us > start_us ? (uint64_t)(end_us - start_us) : 1U;
}

static uint32_t hbprobe_clk_freq_hz(soc_module_clk_t clk_src)
{
    uint32_t freq_hz = 0;
    if (esp_clk_tree_src_get_freq_hz(clk_src, ESP_CLK_TREE_SRC_FREQ_PRECISION_CACHED,
                                     &freq_hz) != ESP_OK) {
        return 0;
    }
    return freq_hz;
}

static uint32_t hbprobe_clk_source_hz(uint32_t src_sel)
{
    switch (src_sel & 0x3U) {
    case 0:
        return hbprobe_clk_freq_hz(SOC_MOD_CLK_XTAL);
    case 1:
        return hbprobe_clk_freq_hz(SOC_MOD_CLK_MPLL);
    case 2:
        return hbprobe_clk_freq_hz(SOC_MOD_CLK_SPLL);
    case 3:
        return hbprobe_clk_freq_hz(SOC_MOD_CLK_CPLL);
    default:
        return 0;
    }
}

static uint32_t hbprobe_flash_clk_source_hz(uint32_t src_sel)
{
    switch (src_sel & 0x3U) {
    case 0:
        return hbprobe_clk_freq_hz(SOC_MOD_CLK_XTAL);
    case 1:
        return hbprobe_clk_freq_hz(SOC_MOD_CLK_SPLL);
    case 2:
        return hbprobe_clk_freq_hz(SOC_MOD_CLK_CPLL);
    default:
        return 0;
    }
}

static uint32_t hbprobe_decode_mspi2_bus_div(uint32_t clock_reg)
{
    if (clock_reg & SPI_MEM_S_SCLK_EQU_SYSCLK) {
        return 1;
    }
    return ((clock_reg >> SPI_MEM_S_SCLKCNT_N_S) & SPI_MEM_S_SCLKCNT_N_V) + 1U;
}

static uint32_t hbprobe_decode_mspi3_bus_div(uint32_t clock_reg)
{
    if (clock_reg & SPI1_MEM_S_CLK_EQU_SYSCLK) {
        return 1;
    }
    return ((clock_reg >> SPI1_MEM_S_CLKCNT_N_S) & SPI1_MEM_S_CLKCNT_N_V) + 1U;
}

static uint32_t hbprobe_decode_flash_bus_div(uint32_t clock_reg)
{
    if (clock_reg & SPI_MEM_C_CLK_EQU_SYSCLK) {
        return 1;
    }
    return ((clock_reg >> SPI_MEM_C_CLKCNT_N_S) & SPI_MEM_C_CLKCNT_N_V) + 1U;
}

static void hbprobe_psram_reg_dump(hbprobe_psram_reg_dump_t *out)
{
    memset(out, 0, sizeof(*out));
    out->magic = HBPROBE_PSRAM_REG_DUMP_MAGIC;
    out->version = 1;

    out->sdk_cpu_mhz = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ;
#if CONFIG_SPIRAM
    out->sdk_spiram_enabled = 1;
#endif
#if CONFIG_SPIRAM_MODE_HEX
    out->sdk_spiram_mode_hex = 1;
#endif
#if CONFIG_SPIRAM_USE_8LINE_MODE
    out->sdk_spiram_use_8line = 1;
#endif
    out->sdk_spiram_speed_mhz = CONFIG_SPIRAM_SPEED;
    out->sdk_flash_freq_mhz = CONFIG_ESPTOOLPY_FLASHFREQ_VAL;
#if CONFIG_FLASHMODE_DIO
    out->sdk_flashmode_dio = 1;
#endif
#if CONFIG_FLASHMODE_QIO
    out->sdk_flashmode_qio = 1;
#endif
    out->sdk_cache_l2_size = CONFIG_CACHE_L2_CACHE_SIZE;
    out->sdk_cache_line_size = CONFIG_CACHE_L2_CACHE_LINE_SIZE;

    rtc_cpu_freq_config_t cpu_cfg = {};
    rtc_clk_cpu_freq_get_config(&cpu_cfg);
    out->runtime_cpu_hz = cpu_cfg.freq_mhz * 1000000U;
    out->runtime_xtal_hz = hbprobe_clk_freq_hz(SOC_MOD_CLK_XTAL);
    out->runtime_apb_hz = hbprobe_clk_freq_hz(SOC_MOD_CLK_APB);
    out->runtime_cpll_hz = hbprobe_clk_freq_hz(SOC_MOD_CLK_CPLL);
    out->runtime_spll_hz = hbprobe_clk_freq_hz(SOC_MOD_CLK_SPLL);
    out->runtime_mpll_hz = hbprobe_clk_freq_hz(SOC_MOD_CLK_MPLL);

    out->hp_peri_clk_ctrl00 = REG_READ(HP_SYS_CLKRST_PERI_CLK_CTRL00_REG);
    out->hp_soc_clk_ctrl0 = REG_READ(HP_SYS_CLKRST_SOC_CLK_CTRL0_REG);
    out->hp_root_clk_ctrl0 = REG_READ(HP_SYS_CLKRST_ROOT_CLK_CTRL0_REG);
    out->hp_root_clk_ctrl1 = REG_READ(HP_SYS_CLKRST_ROOT_CLK_CTRL1_REG);
    out->hp_cpu_clk_status0 = REG_READ(HP_SYS_CLKRST_CPU_CLK_STATUS0_REG);

    out->psram_clk_src_sel = (out->hp_peri_clk_ctrl00 >> HP_SYS_CLKRST_REG_PSRAM_CLK_SRC_SEL_S) &
                             HP_SYS_CLKRST_REG_PSRAM_CLK_SRC_SEL_V;
    out->psram_core_div_reg = (out->hp_peri_clk_ctrl00 >> HP_SYS_CLKRST_REG_PSRAM_CORE_CLK_DIV_NUM_S) &
                              HP_SYS_CLKRST_REG_PSRAM_CORE_CLK_DIV_NUM_V;
    out->psram_core_div = out->psram_core_div_reg + 1U;
    out->psram_src_hz = hbprobe_clk_source_hz(out->psram_clk_src_sel);
    out->psram_core_hz = out->psram_core_div ? out->psram_src_hz / out->psram_core_div : 0U;

    out->mspi2_sram_clk_reg = REG_READ(SPI_MEM_S_SRAM_CLK_REG);
    out->mspi2_bus_div = hbprobe_decode_mspi2_bus_div(out->mspi2_sram_clk_reg);
    out->mspi2_bus_hz = out->mspi2_bus_div ? out->psram_core_hz / out->mspi2_bus_div : 0U;
    out->mspi3_clock_reg = REG_READ(SPI1_MEM_S_CLOCK_REG);
    out->mspi3_bus_div = hbprobe_decode_mspi3_bus_div(out->mspi3_clock_reg);
    out->mspi3_bus_hz = out->mspi3_bus_div ? out->psram_core_hz / out->mspi3_bus_div : 0U;

    out->mspi2_cache_sctrl = REG_READ(SPI_MEM_S_CACHE_SCTRL_REG);
    out->mspi2_sram_cmd = REG_READ(SPI_MEM_S_SRAM_CMD_REG);
    out->mspi2_sram_drd_cmd = REG_READ(SPI_MEM_S_SRAM_DRD_CMD_REG);
    out->mspi2_sram_dwr_cmd = REG_READ(SPI_MEM_S_SRAM_DWR_CMD_REG);
    out->mspi2_smem_ddr = REG_READ(SPI_MEM_S_SMEM_DDR_REG);
    out->mspi2_ctrl1 = REG_READ(SPI_MEM_S_CTRL1_REG);
    out->mspi2_cache_fctrl = REG_READ(SPI_MEM_S_CACHE_FCTRL_REG);
    out->mspi2_smem_ac = REG_READ(SPI_MEM_S_SMEM_AC_REG);
    out->mspi2_timing_cali = REG_READ(SPI_MEM_S_TIMING_CALI_REG);
    out->mspi2_smem_timing_cali = REG_READ(SPI_MEM_S_SMEM_TIMING_CALI_REG);
    out->mspi2_int_st = REG_READ(SPI_MEM_S_INT_ST_REG);

    out->psram_axi_req_en = (out->mspi2_cache_fctrl & SPI_MEM_S_AXI_REQ_EN) ? 1U : 0U;
    out->psram_ar_splice_en = (out->mspi2_ctrl1 & SPI_MEM_S_AR_SPLICE_EN) ? 1U : 0U;
    out->psram_aw_splice_en = (out->mspi2_ctrl1 & SPI_MEM_S_AW_SPLICE_EN) ? 1U : 0U;
    out->psram_ddr_en = (out->mspi2_smem_ddr & SPI_MEM_S_SMEM_DDR_EN) ? 1U : 0U;
    out->psram_oct_cmd_addr_en = ((out->mspi2_sram_cmd & SPI_MEM_S_SCMD_OCT) != 0U) ? 1U : 0U;
    out->psram_hex_data_en = ((out->mspi2_sram_cmd & SPI_MEM_S_SDIN_HEX) &&
                              (out->mspi2_sram_cmd & SPI_MEM_S_SDOUT_HEX)) ? 1U : 0U;
    out->psram_rd_dummy_cycles = ((out->mspi2_cache_sctrl >> SPI_MEM_S_SRAM_RDUMMY_CYCLELEN_S) &
                                  SPI_MEM_S_SRAM_RDUMMY_CYCLELEN_V) + 1U;
    out->psram_wr_dummy_cycles = ((out->mspi2_cache_sctrl >> SPI_MEM_S_SRAM_WDUMMY_CYCLELEN_S) &
                                  SPI_MEM_S_SRAM_WDUMMY_CYCLELEN_V) + 1U;
    out->psram_addr_bits = ((out->mspi2_cache_sctrl >> SPI_MEM_S_SRAM_ADDR_BITLEN_S) &
                            SPI_MEM_S_SRAM_ADDR_BITLEN_V) + 1U;
    out->psram_rd_cmd_bits = ((out->mspi2_sram_drd_cmd >> SPI_MEM_S_CACHE_SRAM_USR_RD_CMD_BITLEN_S) &
                              SPI_MEM_S_CACHE_SRAM_USR_RD_CMD_BITLEN_V) + 1U;
    out->psram_wr_cmd_bits = ((out->mspi2_sram_dwr_cmd >> SPI_MEM_S_CACHE_SRAM_USR_WR_CMD_BITLEN_S) &
                              SPI_MEM_S_CACHE_SRAM_USR_WR_CMD_BITLEN_V) + 1U;
    out->psram_rd_cmd_value = (out->mspi2_sram_drd_cmd >> SPI_MEM_S_CACHE_SRAM_USR_RD_CMD_VALUE_S) &
                              SPI_MEM_S_CACHE_SRAM_USR_RD_CMD_VALUE_V;
    out->psram_wr_cmd_value = (out->mspi2_sram_dwr_cmd >> SPI_MEM_S_CACHE_SRAM_USR_WR_CMD_VALUE_S) &
                              SPI_MEM_S_CACHE_SRAM_USR_WR_CMD_VALUE_V;
    uint32_t psram_error_mask = SPI_MEM_S_ECC_ERR_INT_ST | SPI_MEM_S_PMS_REJECT_INT_ST |
        SPI_MEM_S_AXI_RADDR_ERR_INT_ST | SPI_MEM_S_AXI_WR_FLASH_ERR_INT_ST |
        SPI_MEM_S_AXI_WADDR_ERR_INT_ST | SPI_MEM_S_DQS0_AFIFO_OVF_INT_ST |
        SPI_MEM_S_DQS1_AFIFO_OVF_INT_ST | SPI_MEM_S_BUS_FIFO1_UDF_INT_ST |
        SPI_MEM_S_BUS_FIFO0_UDF_INT_ST;
#ifdef SPI_MEM_S_RX_TRANS_OVF_INT_ST
    psram_error_mask |= SPI_MEM_S_RX_TRANS_OVF_INT_ST;
#endif
#ifdef SPI_MEM_S_TX_TRANS_UDF_INT_ST
    psram_error_mask |= SPI_MEM_S_TX_TRANS_UDF_INT_ST;
#endif
    out->psram_error_int_bits = out->mspi2_int_st & psram_error_mask;

    out->flash_clk_src_sel = (out->hp_peri_clk_ctrl00 >> HP_SYS_CLKRST_REG_FLASH_CLK_SRC_SEL_S) &
                             HP_SYS_CLKRST_REG_FLASH_CLK_SRC_SEL_V;
    out->flash_core_div_reg = (out->hp_peri_clk_ctrl00 >> HP_SYS_CLKRST_REG_FLASH_CORE_CLK_DIV_NUM_S) &
                              HP_SYS_CLKRST_REG_FLASH_CORE_CLK_DIV_NUM_V;
    out->flash_core_div = out->flash_core_div_reg + 1U;
    out->flash_src_hz = hbprobe_flash_clk_source_hz(out->flash_clk_src_sel);
    out->flash_core_hz = out->flash_core_div ? out->flash_src_hz / out->flash_core_div : 0U;
    out->flash_clock_reg = REG_READ(SPI_MEM_C_CLOCK_REG);
    out->flash_bus_div = hbprobe_decode_flash_bus_div(out->flash_clock_reg);
    out->flash_bus_hz = out->flash_bus_div ? out->flash_core_hz / out->flash_bus_div : 0U;
    out->flash_ctrl_reg = REG_READ(SPI_MEM_C_CTRL_REG);
    out->flash_mode_bits = out->flash_ctrl_reg &
        (SPI_MEM_C_FREAD_DUAL | SPI_MEM_C_FREAD_QUAD | SPI_MEM_C_FREAD_DIO |
         SPI_MEM_C_FREAD_QIO | SPI_MEM_C_FCMD_OCT | SPI_MEM_C_FADDR_OCT |
         SPI_MEM_C_FDIN_OCT | SPI_MEM_C_FDOUT_OCT | SPI_MEM_C_FASTRD_MODE);
}

#if HBPROBE_ENABLE_PSRAM_BENCHMARKS
static uint32_t hbprobe_psram_bench_limit_buffer_bytes(uint32_t requested)
{
    if (requested < 64U * 1024U) {
        requested = 64U * 1024U;
    }
    if (requested > 24U * 1024U * 1024U) {
        requested = 24U * 1024U * 1024U;
    }
    return requested & ~63U;
}

static bool hbprobe_psram_bench_dma_copy(async_memcpy_handle_t dma, void *dst, void *src,
                                         size_t len, uint32_t *error)
{
    esp_err_t ret = esp_memcpy_blocking(dma, dst, src, len, -1);
    if (ret != ESP_OK) {
        if (*error == 0U) {
            *error = (uint32_t)ret;
        }
        return false;
    }
    return true;
}

typedef struct {
    SemaphoreHandle_t sem;
    volatile uint32_t completed;
} hbprobe_psram_bench_async_ctx_t;

static IRAM_ATTR bool hbprobe_psram_bench_async_done_cb(async_memcpy_handle_t dma,
                                                        async_memcpy_event_t *event,
                                                        void *cb_args)
{
    (void)dma;
    (void)event;
    hbprobe_psram_bench_async_ctx_t *ctx = (hbprobe_psram_bench_async_ctx_t *)cb_args;
    BaseType_t high_task_wakeup = pdFALSE;
    ctx->completed++;
    xSemaphoreGiveFromISR(ctx->sem, &high_task_wakeup);
    return high_task_wakeup == pdTRUE;
}

static uint32_t hbprobe_psram_bench_normalize_dma_burst(uint32_t burst)
{
    if (burst == 0U) {
        return HBPROBE_PSRAM_BENCH_DEFAULT_DMA_BURST_SIZE;
    }
    if (burst <= 16U) {
        return 16U;
    }
    if (burst <= 32U) {
        return 32U;
    }
    if (burst <= 64U) {
        return 64U;
    }
    return 128U;
}

static uint32_t hbprobe_psram_bench_normalize_chunk(uint32_t chunk)
{
    static const uint32_t valid[] = {
        64U, 256U, 1024U, 2048U, 4096U, 8192U, 32768U,
    };
    if (chunk == 0U) {
        return HBPROBE_PSRAM_BENCH_DEFAULT_CHUNK_BYTES;
    }
    for (size_t i = 0; i < sizeof(valid) / sizeof(valid[0]); i++) {
        if (chunk <= valid[i]) {
            return valid[i];
        }
    }
    return valid[sizeof(valid) / sizeof(valid[0]) - 1U];
}

static uint32_t hbprobe_psram_bench_normalize_dma_transfer(uint32_t transfer)
{
    if (transfer == 0U) {
        return HBPROBE_PSRAM_BENCH_DEFAULT_DMA_TRANSFER_BYTES;
    }
    if (transfer <= 2048U) {
        return 2048U;
    }
    if (transfer <= 4095U) {
        return 4095U;
    }
    return 8192U;
}

static uint32_t hbprobe_psram_bench_normalize_alignment(uint32_t alignment)
{
    if (alignment <= 64U) {
        return 64U;
    }
    if (alignment <= 256U) {
        return 256U;
    }
    return 2048U;
}

static uint32_t hbprobe_psram_bench_normalize_outstanding(uint32_t outstanding)
{
    if (outstanding <= 1U) {
        return 1U;
    }
    if (outstanding <= 2U) {
        return 2U;
    }
    if (outstanding <= 4U) {
        return 4U;
    }
    return 8U;
}

static uint32_t hbprobe_psram_bench_cross_offset(uint32_t alignment, uint32_t transfer_bytes,
                                                 bool page_cross, bool *actual_cross)
{
    *actual_cross = false;
    if (!page_cross) {
        return 0;
    }
    if (alignment == 0U || alignment > HBPROBE_PSRAM_BENCH_PAGE_BYTES) {
        return 0;
    }
    for (uint32_t off = HBPROBE_PSRAM_BENCH_PAGE_BYTES - alignment;
         off > 0U;
         off -= alignment) {
        if (off + transfer_bytes > HBPROBE_PSRAM_BENCH_PAGE_BYTES) {
            *actual_cross = true;
            return off;
        }
        if (off < alignment) {
            break;
        }
    }
    return 0;
}

static bool hbprobe_psram_bench_crosses_2k(const void *ptr, uint32_t len)
{
    if (len == 0U) {
        return false;
    }
    uintptr_t start = (uintptr_t)ptr;
    uintptr_t end = start + len - 1U;
    return (start / HBPROBE_PSRAM_BENCH_PAGE_BYTES) !=
           (end / HBPROBE_PSRAM_BENCH_PAGE_BYTES);
}

static void hbprobe_psram_bench_snapshot_regs(hbprobe_psram_bench_result_t *out)
{
#if SOC_HAS(AXI_GDMA)
    out->axi_dma_misc_conf = AXI_DMA.misc_conf.val;
    out->axi_dma_weight_en = AXI_DMA.weight_en.val;
    out->axi_dma_arb_timeout = AXI_DMA.arb_timeout.val;
    out->axi_dma_in_conf0_ch0 = AXI_DMA.in[0].conf.in_conf0.val;
    out->axi_dma_in_conf0_ch1 = AXI_DMA.in[1].conf.in_conf0.val;
    out->axi_dma_in_conf0_ch2 = AXI_DMA.in[2].conf.in_conf0.val;
    out->axi_dma_out_conf0_ch0 = AXI_DMA.out[0].conf.out_conf0.val;
    out->axi_dma_out_conf0_ch1 = AXI_DMA.out[1].conf.out_conf0.val;
    out->axi_dma_out_conf0_ch2 = AXI_DMA.out[2].conf.out_conf0.val;
    out->axi_dma_in_pri_ch0 = AXI_DMA.in[0].conf.in_pri.val;
    out->axi_dma_in_pri_ch1 = AXI_DMA.in[1].conf.in_pri.val;
    out->axi_dma_in_pri_ch2 = AXI_DMA.in[2].conf.in_pri.val;
    out->axi_dma_out_pri_ch0 = AXI_DMA.out[0].conf.out_pri.val;
    out->axi_dma_out_pri_ch1 = AXI_DMA.out[1].conf.out_pri.val;
    out->axi_dma_out_pri_ch2 = AXI_DMA.out[2].conf.out_pri.val;
#endif
    out->hp_system_core_bus_cache = HP_SYSTEM.tcm_ram_wrr_config.val;
}

static void hbprobe_psram_bench(uint32_t buffer_bytes, uint32_t iterations,
                                uint32_t dma_burst_size, uint32_t bench_chunk_bytes,
                                uint32_t dma_transfer_bytes, uint32_t alignment_bytes,
                                uint32_t dma_outstanding, bool page_cross, bool verify,
                                hbprobe_psram_bench_result_t *out)
{
    memset(out, 0, sizeof(*out));
    out->magic = HBPROBE_PSRAM_BENCH_MAGIC;
    out->version = 3;
    out->buffer_bytes = hbprobe_psram_bench_limit_buffer_bytes(buffer_bytes);
    out->iterations = iterations == 0U ? 3U : iterations;
    if (out->iterations > 20U) {
        out->iterations = 20U;
    }
    out->dma_burst_size = hbprobe_psram_bench_normalize_dma_burst(dma_burst_size);
    out->bench_chunk_bytes = hbprobe_psram_bench_normalize_chunk(bench_chunk_bytes);
    out->dma_transfer_bytes = hbprobe_psram_bench_normalize_dma_transfer(dma_transfer_bytes);
    out->alignment_bytes = hbprobe_psram_bench_normalize_alignment(alignment_bytes);
    out->dma_outstanding = hbprobe_psram_bench_normalize_outstanding(dma_outstanding);
    bool actual_page_cross = false;
    const uint32_t page_cross_offset = hbprobe_psram_bench_cross_offset(out->alignment_bytes,
                                                                        out->dma_transfer_bytes,
                                                                        page_cross,
                                                                        &actual_page_cross);
    out->page_cross_requested = actual_page_cross ? 1U : 0U;
    out->src_offset_bytes = page_cross_offset;
    out->dst_offset_bytes = page_cross_offset;

    out->psram_free_before = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    out->psram_largest_before =
        (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    out->internal_free_before =
        (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    out->internal_largest_before =
        (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);

    const uint32_t psram_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_8BIT;
    const uint32_t internal_caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT;
    const uint32_t alloc_extra = HBPROBE_PSRAM_BENCH_PAGE_BYTES + out->alignment_bytes +
                                 out->dma_transfer_bytes;
    const uint32_t psram_alloc_bytes = out->buffer_bytes + alloc_extra;

    uint8_t *psram_a_base = heap_caps_aligned_alloc(out->alignment_bytes, psram_alloc_bytes, psram_caps);
    if (!psram_a_base) {
        out->alloc_error = 1;
        return;
    }
    uint8_t *psram_b_base = heap_caps_aligned_alloc(out->alignment_bytes, psram_alloc_bytes, psram_caps);
    if (!psram_b_base) {
        out->alloc_error = 2;
    }
    uint8_t *psram_a = psram_a_base + out->src_offset_bytes;
    uint8_t *psram_b = psram_b_base ? psram_b_base + out->dst_offset_bytes : NULL;
    out->src_addr_low = (uint32_t)(uintptr_t)psram_a;
    out->dst_addr_low = (uint32_t)(uintptr_t)psram_b;

    size_t pair_bytes = HBPROBE_PSRAM_BENCH_INTERNAL_PAIR_MAX_BYTES;
    if (pair_bytes > out->internal_largest_before) {
        pair_bytes = out->internal_largest_before;
    }
    pair_bytes &= ~(CACHE_SYNC_LINE_SIZE * 2U - 1U);
    size_t chunk_bytes = pair_bytes / 2U;
    uint8_t *internal_pair = NULL;
    uint8_t *internal = NULL;
    uint8_t *internal_b = NULL;
    bool internal_uses_pair = false;
    while (pair_bytes >= HBPROBE_PSRAM_BENCH_INTERNAL_PAIR_MIN_BYTES) {
        internal_pair = heap_caps_aligned_alloc(CACHE_SYNC_LINE_SIZE, pair_bytes, internal_caps);
        if (internal_pair) {
            chunk_bytes = pair_bytes / 2U;
            internal = internal_pair;
            internal_b = internal_pair + chunk_bytes;
            internal_uses_pair = true;
            break;
        }
        pair_bytes /= 2U;
        pair_bytes &= ~(CACHE_SYNC_LINE_SIZE * 2U - 1U);
    }

    if (chunk_bytes < 32U * 1024U) {
        heap_caps_free(internal_pair);
        internal_pair = NULL;
        internal = NULL;
        internal_b = NULL;
        internal_uses_pair = false;
        chunk_bytes = 64U * 1024U;
        while (chunk_bytes >= 4U * 1024U) {
            internal = heap_caps_aligned_alloc(CACHE_SYNC_LINE_SIZE, chunk_bytes, internal_caps);
            internal_b = heap_caps_aligned_alloc(CACHE_SYNC_LINE_SIZE, chunk_bytes, internal_caps);
            if (internal && internal_b) {
                break;
            }
            heap_caps_free(internal);
            heap_caps_free(internal_b);
            internal = NULL;
            internal_b = NULL;
            chunk_bytes /= 2U;
        }
    }
    if (!internal || !internal_b) {
        out->alloc_error |= 4U;
    } else {
        if (chunk_bytes > out->bench_chunk_bytes) {
            chunk_bytes = out->bench_chunk_bytes;
        }
        out->internal_chunk_bytes = (uint32_t)chunk_bytes;
        out->dma_chunk_bytes = (uint32_t)chunk_bytes;
        out->dma_psram_chunk_bytes = out->dma_transfer_bytes;
        memset(internal, 0x5a, chunk_bytes);
        memset(internal_b, 0xa5, chunk_bytes);
    }

    const uint32_t words = out->buffer_bytes / sizeof(uint32_t);
    volatile uint32_t *psram_words = (volatile uint32_t *)psram_a;
    uint32_t checksum = 0;

    int64_t t0 = esp_timer_get_time();
    for (uint32_t iter = 0; iter < out->iterations; iter++) {
        uint32_t seed = 0x9e3779b9U + iter;
        for (uint32_t i = 0; i < words; i++) {
            psram_words[i] = seed ^ i;
        }
    }
    int64_t t1 = esp_timer_get_time();
    out->write32_us = hbprobe_elapsed_us(t0, t1);
    out->write32_bytes = (uint64_t)out->buffer_bytes * out->iterations;

    t0 = esp_timer_get_time();
    for (uint32_t iter = 0; iter < out->iterations; iter++) {
        uint32_t local = 0;
        for (uint32_t i = 0; i < words; i++) {
            local ^= psram_words[i] + (i * 17U);
        }
        checksum ^= local + iter;
    }
    t1 = esp_timer_get_time();
    out->read32_us = hbprobe_elapsed_us(t0, t1);
    out->read32_bytes = (uint64_t)out->buffer_bytes * out->iterations;
    out->checksum = checksum;

    t0 = esp_timer_get_time();
    for (uint32_t iter = 0; iter < out->iterations; iter++) {
        memset(psram_a, (int)(0xa5U + iter), out->buffer_bytes);
    }
    t1 = esp_timer_get_time();
    out->memset_us = hbprobe_elapsed_us(t0, t1);
    out->memset_bytes = (uint64_t)out->buffer_bytes * out->iterations;

    if (internal) {
        t0 = esp_timer_get_time();
        for (uint32_t iter = 0; iter < out->iterations; iter++) {
            for (uint32_t off = 0; off < out->buffer_bytes; off += (uint32_t)chunk_bytes) {
                uint32_t len = out->buffer_bytes - off;
                if (len > chunk_bytes) {
                    len = (uint32_t)chunk_bytes;
                }
                memcpy(internal, psram_a + off, len);
                checksum ^= internal[(len - 1U) & ~(uint32_t)3U];
            }
        }
        t1 = esp_timer_get_time();
        out->memcpy_psram_to_internal_us = hbprobe_elapsed_us(t0, t1);
        out->memcpy_psram_to_internal_bytes = (uint64_t)out->buffer_bytes * out->iterations;

        t0 = esp_timer_get_time();
        for (uint32_t iter = 0; iter < out->iterations; iter++) {
            internal[0] = (uint8_t)iter;
            for (uint32_t off = 0; off < out->buffer_bytes; off += (uint32_t)chunk_bytes) {
                uint32_t len = out->buffer_bytes - off;
                if (len > chunk_bytes) {
                    len = (uint32_t)chunk_bytes;
                }
                memcpy(psram_a + off, internal, len);
            }
        }
        t1 = esp_timer_get_time();
        out->memcpy_internal_to_psram_us = hbprobe_elapsed_us(t0, t1);
        out->memcpy_internal_to_psram_bytes = (uint64_t)out->buffer_bytes * out->iterations;

        t0 = esp_timer_get_time();
        for (uint32_t iter = 0; iter < out->iterations; iter++) {
            internal[0] = (uint8_t)(0x40U + iter);
            for (uint32_t off = 0; off < out->buffer_bytes; off += (uint32_t)chunk_bytes) {
                uint32_t len = out->buffer_bytes - off;
                if (len > chunk_bytes) {
                    len = (uint32_t)chunk_bytes;
                }
                memcpy(internal_b, internal, len);
                checksum ^= internal_b[(len - 1U) & ~(uint32_t)3U];
            }
        }
        t1 = esp_timer_get_time();
        out->memcpy_internal_to_internal_us = hbprobe_elapsed_us(t0, t1);
        out->memcpy_internal_to_internal_bytes = (uint64_t)out->buffer_bytes * out->iterations;
    }

    if (psram_b) {
        t0 = esp_timer_get_time();
        for (uint32_t iter = 0; iter < out->iterations; iter++) {
            memcpy(psram_b, psram_a, out->buffer_bytes);
            checksum ^= psram_b[(out->buffer_bytes - 1U) & ~(uint32_t)3U];
        }
        t1 = esp_timer_get_time();
        out->memcpy_psram_to_psram_us = hbprobe_elapsed_us(t0, t1);
        out->memcpy_psram_to_psram_bytes = (uint64_t)out->buffer_bytes * out->iterations;
    }

    async_memcpy_handle_t dma = NULL;
    async_memcpy_config_t dma_config = ASYNC_MEMCPY_DEFAULT_CONFIG();
    dma_config.backlog = out->dma_outstanding;
    dma_config.dma_burst_size = out->dma_burst_size;
#if SOC_HAS(AXI_GDMA)
    esp_err_t dma_ret = esp_async_memcpy_install_gdma_axi(&dma_config, &dma);
#else
    esp_err_t dma_ret = esp_async_memcpy_install(&dma_config, &dma);
#endif
    if (dma_ret != ESP_OK) {
        out->dma_error = (uint32_t)dma_ret;
    }
    hbprobe_psram_bench_snapshot_regs(out);
    uint32_t dma_error = out->dma_error;
    const uint32_t internal_dma_transfer = out->dma_transfer_bytes > chunk_bytes ?
                                           (uint32_t)chunk_bytes :
                                           out->dma_transfer_bytes;

    if (dma && internal && dma_error == 0U) {
        t0 = esp_timer_get_time();
        bool ok = true;
        for (uint32_t iter = 0; iter < out->iterations && ok; iter++) {
            for (uint32_t off = 0; off < out->buffer_bytes; off += internal_dma_transfer) {
                uint32_t len = out->buffer_bytes - off;
                if (len > internal_dma_transfer) {
                    len = internal_dma_transfer;
                }
                out->src_cross_2k_count += hbprobe_psram_bench_crosses_2k(psram_a + off, len) ? 1U : 0U;
                out->transfer_count++;
                ok = hbprobe_psram_bench_dma_copy(dma, internal, psram_a + off, len, &dma_error);
            }
            checksum ^= internal[(chunk_bytes - 1U) & ~(uint32_t)3U];
        }
        t1 = esp_timer_get_time();
        if (ok) {
            out->dma_psram_to_internal_us = hbprobe_elapsed_us(t0, t1);
            out->dma_psram_to_internal_bytes = (uint64_t)out->buffer_bytes * out->iterations;
            if (verify) {
                const uint32_t last_off = out->buffer_bytes > (uint32_t)chunk_bytes ?
                    out->buffer_bytes - (uint32_t)chunk_bytes : 0U;
                const uint32_t last_len = out->buffer_bytes - last_off;
                out->verify_checks++;
                if (memcmp(internal, psram_a + last_off, last_len) != 0) {
                    out->verify_error |= HBPROBE_PSRAM_BENCH_VERIFY_PSRAM_TO_INTERNAL;
                }
            }
        }
    }

    if (dma && internal && dma_error == 0U) {
        t0 = esp_timer_get_time();
        bool ok = true;
        for (uint32_t iter = 0; iter < out->iterations && ok; iter++) {
            internal[0] = (uint8_t)(0x80U + iter);
            for (uint32_t off = 0; off < out->buffer_bytes; off += internal_dma_transfer) {
                uint32_t len = out->buffer_bytes - off;
                if (len > internal_dma_transfer) {
                    len = internal_dma_transfer;
                }
                out->dst_cross_2k_count += hbprobe_psram_bench_crosses_2k(psram_a + off, len) ? 1U : 0U;
                out->transfer_count++;
                ok = hbprobe_psram_bench_dma_copy(dma, psram_a + off, internal, len, &dma_error);
            }
        }
        t1 = esp_timer_get_time();
        if (ok) {
            out->dma_internal_to_psram_us = hbprobe_elapsed_us(t0, t1);
            out->dma_internal_to_psram_bytes = (uint64_t)out->buffer_bytes * out->iterations;
            if (verify) {
                out->verify_checks++;
                for (uint32_t off = 0; off < out->buffer_bytes; off += (uint32_t)chunk_bytes) {
                    uint32_t len = out->buffer_bytes - off;
                    if (len > chunk_bytes) {
                        len = (uint32_t)chunk_bytes;
                    }
                    if (memcmp(psram_a + off, internal, len) != 0) {
                        out->verify_error |= HBPROBE_PSRAM_BENCH_VERIFY_INTERNAL_TO_PSRAM;
                        break;
                    }
                }
            }
        }
    }

    if (dma && internal && internal_b && dma_error == 0U) {
        t0 = esp_timer_get_time();
        bool ok = true;
        for (uint32_t iter = 0; iter < out->iterations && ok; iter++) {
            internal[0] = (uint8_t)(0xc0U + iter);
            for (uint32_t off = 0; off < out->buffer_bytes; off += internal_dma_transfer) {
                uint32_t len = out->buffer_bytes - off;
                if (len > internal_dma_transfer) {
                    len = internal_dma_transfer;
                }
                out->transfer_count++;
                ok = hbprobe_psram_bench_dma_copy(dma, internal_b, internal, len, &dma_error);
            }
            checksum ^= internal_b[(chunk_bytes - 1U) & ~(uint32_t)3U];
        }
        t1 = esp_timer_get_time();
        if (ok) {
            out->dma_internal_to_internal_us = hbprobe_elapsed_us(t0, t1);
            out->dma_internal_to_internal_bytes = (uint64_t)out->buffer_bytes * out->iterations;
            if (verify) {
                out->verify_checks++;
                if (memcmp(internal_b, internal, chunk_bytes) != 0) {
                    out->verify_error |= HBPROBE_PSRAM_BENCH_VERIFY_INTERNAL_TO_INTERNAL;
                }
            }
        }
    }

    if (dma && psram_b && dma_error == 0U) {
        const uint32_t psram_chunk = out->dma_psram_chunk_bytes ? out->dma_psram_chunk_bytes : (uint32_t)chunk_bytes;
        t0 = esp_timer_get_time();
        bool ok = true;
        for (uint32_t iter = 0; iter < out->iterations && ok; iter++) {
            for (uint32_t off = 0; off < out->buffer_bytes; off += psram_chunk) {
                uint32_t len = out->buffer_bytes - off;
                if (len > psram_chunk) {
                    len = psram_chunk;
                }
                out->src_cross_2k_count += hbprobe_psram_bench_crosses_2k(psram_a + off, len) ? 1U : 0U;
                out->dst_cross_2k_count += hbprobe_psram_bench_crosses_2k(psram_b + off, len) ? 1U : 0U;
                out->transfer_count++;
                ok = hbprobe_psram_bench_dma_copy(dma, psram_b + off, psram_a + off, len, &dma_error);
            }
            checksum ^= psram_b[(out->buffer_bytes - 1U) & ~(uint32_t)3U];
        }
        t1 = esp_timer_get_time();
        if (ok) {
            out->dma_psram_to_psram_us = hbprobe_elapsed_us(t0, t1);
            out->dma_psram_to_psram_bytes = (uint64_t)out->buffer_bytes * out->iterations;
            if (verify) {
                out->verify_checks++;
                if (memcmp(psram_b, psram_a, out->buffer_bytes) != 0) {
                    out->verify_error |= HBPROBE_PSRAM_BENCH_VERIFY_PSRAM_TO_PSRAM;
                }
            }
        }
    }

    if (dma && psram_b && dma_error == 0U) {
        hbprobe_psram_bench_async_ctx_t async_ctx = {
            .sem = xSemaphoreCreateCounting(out->dma_outstanding, 0),
            .completed = 0,
        };
        if (!async_ctx.sem) {
            out->dma_async_error = ESP_ERR_NO_MEM;
        } else {
            uint32_t inflight = 0;
            uint32_t submitted = 0;
            bool ok = true;
            t0 = esp_timer_get_time();
            for (uint32_t iter = 0; iter < out->iterations && ok; iter++) {
                for (uint32_t off = 0; off < out->buffer_bytes && ok; off += out->dma_transfer_bytes) {
                    uint32_t len = out->buffer_bytes - off;
                    if (len > out->dma_transfer_bytes) {
                        len = out->dma_transfer_bytes;
                    }
                    while (inflight >= out->dma_outstanding) {
                        if (xSemaphoreTake(async_ctx.sem, pdMS_TO_TICKS(1000)) != pdTRUE) {
                            out->dma_async_error = ESP_ERR_TIMEOUT;
                            ok = false;
                            break;
                        }
                        inflight--;
                    }
                    if (!ok) {
                        break;
                    }
                    esp_err_t ret = esp_async_memcpy(dma, psram_b + off, psram_a + off, len,
                                                     hbprobe_psram_bench_async_done_cb,
                                                     &async_ctx);
                    if (ret != ESP_OK) {
                        out->dma_async_error = (uint32_t)ret;
                        ok = false;
                        break;
                    }
                    submitted++;
                    inflight++;
                    if (inflight > out->dma_async_max_inflight) {
                        out->dma_async_max_inflight = inflight;
                    }
                }
            }
            while (inflight > 0U) {
                if (xSemaphoreTake(async_ctx.sem, pdMS_TO_TICKS(1000)) != pdTRUE) {
                    out->dma_async_error = ESP_ERR_TIMEOUT;
                    break;
                }
                inflight--;
            }
            t1 = esp_timer_get_time();
            out->dma_async_submit_count = submitted;
            out->dma_async_complete_count = async_ctx.completed;
            if (out->dma_async_error == 0U && async_ctx.completed == submitted) {
                out->dma_async_psram_to_psram_us = hbprobe_elapsed_us(t0, t1);
                out->dma_async_psram_to_psram_bytes = (uint64_t)out->buffer_bytes * out->iterations;
            }
            vSemaphoreDelete(async_ctx.sem);
        }
    }

    if (dma) {
        esp_async_memcpy_uninstall(dma);
    }
    out->dma_error = dma_error;
    out->checksum ^= checksum;

    if (internal_uses_pair) {
        heap_caps_free(internal_pair);
    } else {
        heap_caps_free(internal_b);
        heap_caps_free(internal);
    }
    heap_caps_free(psram_b_base);
    heap_caps_free(psram_a_base);
    out->psram_free_after = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    out->psram_largest_after =
        (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

typedef struct {
    SemaphoreHandle_t done_sem;
    volatile uint32_t completed;
} hbprobe_psram_dma_ring_ctx_t;

static IRAM_ATTR bool hbprobe_psram_dma_ring_rx_done_cb(gdma_channel_handle_t dma_chan,
                                                        gdma_event_data_t *event_data,
                                                        void *user_data)
{
    (void)dma_chan;
    (void)event_data;
    hbprobe_psram_dma_ring_ctx_t *ctx = (hbprobe_psram_dma_ring_ctx_t *)user_data;
    BaseType_t high_task_wakeup = pdFALSE;
    ctx->completed++;
    xSemaphoreGiveFromISR(ctx->done_sem, &high_task_wakeup);
    return high_task_wakeup == pdTRUE;
}

static uint32_t hbprobe_psram_dma_ring_normalize_direction(uint32_t direction)
{
    if (direction > HBPROBE_PSRAM_DMA_RING_DIRECTION_PSRAM_TO_INTERNAL) {
        return HBPROBE_PSRAM_DMA_RING_DIRECTION_PSRAM_TO_PSRAM;
    }
    return direction;
}

static uint32_t hbprobe_psram_dma_ring_normalize_descriptor_bytes(uint32_t bytes)
{
    static const uint32_t valid[] = {
        4095U, 8192U, 16384U, 32768U, 65536U,
    };
    if (bytes == 0U) {
        return 0U;
    }
    for (size_t i = 0; i < sizeof(valid) / sizeof(valid[0]); i++) {
        if (bytes <= valid[i]) {
            return valid[i];
        }
    }
    return valid[sizeof(valid) / sizeof(valid[0]) - 1U];
}

static uint32_t hbprobe_psram_dma_ring_max_payload_for_alignment(uint32_t alignment)
{
    if (alignment == 0U) {
        alignment = 1U;
    }
    uint32_t max_payload = 4095U & ~(alignment - 1U);
    return max_payload ? max_payload : 4095U;
}

static uint32_t hbprobe_psram_dma_ring_count_nodes(uint32_t total_bytes, uint32_t logical_chunk,
                                                   uint32_t alignment)
{
    const uint32_t max_payload = hbprobe_psram_dma_ring_max_payload_for_alignment(alignment);
    uint32_t nodes = 0;
    if (logical_chunk == 0U) {
        logical_chunk = total_bytes;
    }
    for (uint32_t off = 0; off < total_bytes; off += logical_chunk) {
        uint32_t len = total_bytes - off;
        if (len > logical_chunk) {
            len = logical_chunk;
        }
        nodes += (len + max_payload - 1U) / max_payload;
    }
    return nodes ? nodes : 1U;
}

static esp_err_t hbprobe_psram_dma_ring_mount(gdma_link_list_handle_t list,
                                              uint8_t *linear_buffer,
                                              uint8_t *repeat_buffer,
                                              uint32_t repeat_buffer_bytes,
                                              uint32_t total_bytes,
                                              uint32_t logical_chunk,
                                              uint32_t alignment,
                                              bool mark_eof,
                                              uint32_t *mounted_nodes)
{
    int start_index = 0;
    int end_index = -1;
    uint32_t nodes = 0;
    if (logical_chunk == 0U) {
        logical_chunk = total_bytes;
    }
    for (uint32_t off = 0; off < total_bytes; off += logical_chunk) {
        uint32_t len = total_bytes - off;
        if (len > logical_chunk) {
            len = logical_chunk;
        }
        uint8_t *buffer = linear_buffer ? linear_buffer + off : repeat_buffer;
        if (!linear_buffer && repeat_buffer_bytes && len > repeat_buffer_bytes) {
            len = repeat_buffer_bytes;
        }
        const bool final = (off + len) >= total_bytes;
        gdma_buffer_mount_config_t config = {
            .buffer = buffer,
            .buffer_alignment = alignment,
            .length = len,
            .flags = {
                .mark_eof = mark_eof && final,
                .mark_final = final ? GDMA_FINAL_LINK_TO_NULL : GDMA_FINAL_LINK_TO_DEFAULT,
            },
        };
        esp_err_t ret = gdma_link_mount_buffers(list, start_index, &config, 1, &end_index);
        if (ret != ESP_OK) {
            return ret;
        }
        nodes += hbprobe_psram_dma_ring_count_nodes(len, len, alignment);
        start_index = end_index + 1;
    }
    if (mounted_nodes) {
        *mounted_nodes = nodes;
    }
    return ESP_OK;
}

static void hbprobe_psram_dma_ring_reset_owners(gdma_link_list_handle_t list, uint32_t nodes)
{
    for (uint32_t i = 0; i < nodes; i++) {
        gdma_link_set_owner(list, (int)i, GDMA_LLI_OWNER_DMA);
    }
}

static void hbprobe_psram_dma_ring_bench(uint32_t buffer_bytes, uint32_t iterations, bool verify,
                                         hbprobe_psram_dma_ring_bench_result_t *out)
{
    memset(out, 0, sizeof(*out));
    out->magic = HBPROBE_PSRAM_DMA_RING_BENCH_MAGIC;
    out->version = 1;
    out->direction = (uint16_t)hbprobe_psram_dma_ring_normalize_direction(s_psram_dma_ring_direction);
    out->buffer_bytes = hbprobe_psram_bench_limit_buffer_bytes(buffer_bytes);
    out->iterations = iterations ? iterations : 1U;
    if (out->iterations > 1U) {
        out->iterations = 1U;
    }
    out->descriptor_payload_bytes =
        hbprobe_psram_dma_ring_normalize_descriptor_bytes(s_psram_dma_ring_descriptor_bytes);
    out->data_burst_bytes = hbprobe_psram_bench_normalize_dma_burst(s_psram_dma_ring_data_burst_bytes);
    out->descriptor_burst_enabled = 1U;
    out->link_items_in_psram = s_psram_dma_ring_link_in_psram ? 1U : 0U;
    out->priority = s_psram_dma_ring_priority > 5U ? 5U : s_psram_dma_ring_priority;
    out->weight = s_psram_dma_ring_weight;

    out->psram_free_before = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    out->psram_largest_before =
        (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    out->internal_free_before =
        (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    out->internal_largest_before =
        (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);

    const uint32_t psram_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_8BIT;
    const uint32_t internal_caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT;
    uint8_t *psram_a = NULL;
    uint8_t *psram_b = NULL;
    uint8_t *internal = NULL;
    gdma_channel_handle_t tx_chan = NULL;
    gdma_channel_handle_t rx_chan = NULL;
    gdma_link_list_handle_t tx_link = NULL;
    gdma_link_list_handle_t rx_link = NULL;
    hbprobe_psram_dma_ring_ctx_t ctx = {0};

    int64_t setup_start = esp_timer_get_time();

    psram_a = heap_caps_aligned_alloc(CACHE_SYNC_LINE_SIZE, out->buffer_bytes, psram_caps);
    if (!psram_a) {
        out->alloc_error = 1U;
        goto done;
    }
    if (out->direction == HBPROBE_PSRAM_DMA_RING_DIRECTION_PSRAM_TO_PSRAM ||
        out->direction == HBPROBE_PSRAM_DMA_RING_DIRECTION_INTERNAL_TO_PSRAM) {
        psram_b = heap_caps_aligned_alloc(CACHE_SYNC_LINE_SIZE, out->buffer_bytes, psram_caps);
        if (!psram_b) {
            out->alloc_error = 2U;
            goto done;
        }
    }

    uint32_t internal_chunk = HBPROBE_PSRAM_DMA_RING_MAX_INTERNAL_CHUNK_BYTES;
    if (internal_chunk > out->internal_largest_before) {
        internal_chunk = out->internal_largest_before & ~(CACHE_SYNC_LINE_SIZE - 1U);
    }
    if (out->descriptor_payload_bytes != 0U && internal_chunk > out->descriptor_payload_bytes) {
        internal_chunk = out->descriptor_payload_bytes;
    }
    while (internal_chunk >= HBPROBE_PSRAM_DMA_RING_MIN_INTERNAL_CHUNK_BYTES) {
        internal = heap_caps_aligned_alloc(CACHE_SYNC_LINE_SIZE, internal_chunk, internal_caps);
        if (internal) {
            break;
        }
        internal_chunk >>= 1;
        internal_chunk &= ~(CACHE_SYNC_LINE_SIZE - 1U);
    }
    if (!internal) {
        out->alloc_error |= 4U;
        goto done;
    }
    out->internal_chunk_bytes = internal_chunk;
    out->src_addr_low = (uint32_t)(uintptr_t)psram_a;
    out->dst_addr_low = (uint32_t)(uintptr_t)(psram_b ? psram_b : internal);

    for (uint32_t i = 0; i < internal_chunk; i++) {
        internal[i] = (uint8_t)(0x5aU ^ i);
    }
    for (uint32_t i = 0; i < out->buffer_bytes; i++) {
        psram_a[i] = (uint8_t)(0xa5U ^ i);
    }
    if (psram_b) {
        memset(psram_b, 0, out->buffer_bytes);
    }

    gdma_channel_alloc_config_t chan_config = {
        .intr_priority = 0,
        .flags = {
            .isr_cache_safe = 1,
        },
    };
#if SOC_HAS(AXI_GDMA)
    esp_err_t ret = gdma_new_axi_channel(&chan_config, &tx_chan, &rx_chan);
#else
    esp_err_t ret = ESP_ERR_NOT_SUPPORTED;
#endif
    if (ret != ESP_OK) {
        out->setup_error = (uint32_t)ret;
        goto done;
    }
    gdma_reset(tx_chan);
    gdma_reset(rx_chan);
    gdma_strategy_config_t strategy = {
        .owner_check = true,
        .auto_update_desc = true,
        .eof_till_data_popped = true,
    };
    gdma_apply_strategy(tx_chan, &strategy);
    gdma_apply_strategy(rx_chan, &strategy);
    gdma_transfer_config_t transfer_cfg = {
        .max_data_burst_size = out->data_burst_bytes,
        .access_ext_mem = true,
    };
    ret = gdma_config_transfer(tx_chan, &transfer_cfg);
    if (ret == ESP_OK) {
        ret = gdma_config_transfer(rx_chan, &transfer_cfg);
    }
    if (ret != ESP_OK) {
        out->setup_error = (uint32_t)ret;
        goto done;
    }
    size_t tx_int_alignment = 0;
    size_t tx_ext_alignment = 0;
    size_t rx_int_alignment = 0;
    size_t rx_ext_alignment = 0;
    gdma_get_alignment_constraints(tx_chan, &tx_int_alignment, &tx_ext_alignment);
    gdma_get_alignment_constraints(rx_chan, &rx_int_alignment, &rx_ext_alignment);
    out->tx_int_alignment = (uint32_t)tx_int_alignment;
    out->tx_ext_alignment = (uint32_t)tx_ext_alignment;
    out->rx_int_alignment = (uint32_t)rx_int_alignment;
    out->rx_ext_alignment = (uint32_t)rx_ext_alignment;
    if (out->priority) {
        gdma_set_priority(tx_chan, out->priority);
        gdma_set_priority(rx_chan, out->priority);
    }
#if SOC_GDMA_SUPPORT_WEIGHTED_ARBITRATION
    if (out->weight) {
        gdma_set_weight(tx_chan, out->weight);
        gdma_set_weight(rx_chan, out->weight);
    }
#endif

    gdma_trigger_t m2m_trigger = GDMA_MAKE_TRIGGER(GDMA_TRIG_PERIPH_M2M, 0);
    uint32_t free_m2m_id_mask = 0;
    ret = gdma_get_free_m2m_trig_id_mask(tx_chan, &free_m2m_id_mask);
    if (ret == ESP_OK && free_m2m_id_mask == 0U) {
        ret = ESP_ERR_NOT_FOUND;
    }
    if (ret == ESP_OK) {
        m2m_trigger.instance_id = __builtin_ctz(free_m2m_id_mask);
        ret = gdma_connect(rx_chan, m2m_trigger);
    }
    if (ret == ESP_OK) {
        ret = gdma_connect(tx_chan, m2m_trigger);
    }
    if (ret != ESP_OK) {
        out->setup_error = (uint32_t)ret;
        goto done;
    }
    ctx.done_sem = xSemaphoreCreateBinary();
    if (!ctx.done_sem) {
        out->setup_error = ESP_ERR_NO_MEM;
        goto done;
    }
    gdma_rx_event_callbacks_t rx_cbs = {
        .on_recv_eof = hbprobe_psram_dma_ring_rx_done_cb,
    };
    ret = gdma_register_rx_event_callbacks(rx_chan, &rx_cbs, &ctx);
    if (ret != ESP_OK) {
        out->setup_error = (uint32_t)ret;
        goto done;
    }

    const bool link_in_psram = s_psram_dma_ring_link_in_psram;
    const uint32_t tx_alignment =
        (out->direction == HBPROBE_PSRAM_DMA_RING_DIRECTION_INTERNAL_TO_PSRAM) ?
        out->tx_int_alignment : out->tx_ext_alignment;
    const uint32_t rx_alignment =
        (out->direction == HBPROBE_PSRAM_DMA_RING_DIRECTION_PSRAM_TO_INTERNAL) ?
        out->rx_int_alignment : out->rx_ext_alignment;
    const bool tx_repeated_internal =
        out->direction == HBPROBE_PSRAM_DMA_RING_DIRECTION_INTERNAL_TO_PSRAM;
    const bool rx_repeated_internal =
        out->direction == HBPROBE_PSRAM_DMA_RING_DIRECTION_PSRAM_TO_INTERNAL;
    const uint32_t tx_logical_chunk = tx_repeated_internal ?
        internal_chunk : out->descriptor_payload_bytes;
    const uint32_t rx_logical_chunk = rx_repeated_internal ?
        internal_chunk : out->descriptor_payload_bytes;
    out->tx_node_count = hbprobe_psram_dma_ring_count_nodes(out->buffer_bytes,
                                                            tx_logical_chunk,
                                                            tx_alignment);
    out->rx_node_count = hbprobe_psram_dma_ring_count_nodes(out->buffer_bytes,
                                                            rx_logical_chunk,
                                                            rx_alignment);
    gdma_link_list_config_t tx_link_config = {
        .num_items = out->tx_node_count,
        .item_alignment = 8,
        .flags = {
            .items_in_ext_mem = link_in_psram,
            .check_owner = true,
        },
    };
    gdma_link_list_config_t rx_link_config = {
        .num_items = out->rx_node_count,
        .item_alignment = 8,
        .flags = {
            .items_in_ext_mem = link_in_psram,
            .check_owner = true,
        },
    };
    ret = gdma_new_link_list(&tx_link_config, &tx_link);
    if (ret == ESP_OK) {
        ret = gdma_new_link_list(&rx_link_config, &rx_link);
    }
    if (ret != ESP_OK) {
        out->setup_error = (uint32_t)ret;
        goto done;
    }

    uint8_t *tx_linear = tx_repeated_internal ? NULL : psram_a;
    uint8_t *tx_repeat = tx_repeated_internal ? internal : NULL;
    uint8_t *rx_linear = NULL;
    uint8_t *rx_repeat = NULL;
    if (rx_repeated_internal) {
        rx_repeat = internal;
    } else {
        rx_linear = (out->direction == HBPROBE_PSRAM_DMA_RING_DIRECTION_PSRAM_TO_PSRAM) ?
            psram_b : psram_b;
    }
    uint32_t mounted_tx_nodes = 0;
    uint32_t mounted_rx_nodes = 0;
    ret = hbprobe_psram_dma_ring_mount(tx_link, tx_linear, tx_repeat, internal_chunk,
                                       out->buffer_bytes, tx_logical_chunk,
                                       tx_alignment, true, &mounted_tx_nodes);
    if (ret == ESP_OK) {
        ret = hbprobe_psram_dma_ring_mount(rx_link, rx_linear, rx_repeat, internal_chunk,
                                           out->buffer_bytes, rx_logical_chunk,
                                           rx_alignment, true, &mounted_rx_nodes);
    }
    if (ret != ESP_OK) {
        out->setup_error = (uint32_t)ret;
        goto done;
    }
    out->tx_node_count = mounted_tx_nodes;
    out->rx_node_count = mounted_rx_nodes;

    out->axi_dma_misc_conf = AXI_DMA.misc_conf.val;
    out->axi_dma_weight_en = AXI_DMA.weight_en.val;
    out->axi_dma_arb_timeout = AXI_DMA.arb_timeout.val;
    out->axi_dma_in_conf0_ch0 = AXI_DMA.in[0].conf.in_conf0.val;
    out->axi_dma_out_conf0_ch0 = AXI_DMA.out[0].conf.out_conf0.val;
    out->axi_dma_in_pri_ch0 = AXI_DMA.in[0].conf.in_pri.val;
    out->axi_dma_out_pri_ch0 = AXI_DMA.out[0].conf.out_pri.val;
    out->hp_system_tcm_ram_wrr_config = HP_SYSTEM.tcm_ram_wrr_config.val;

    int64_t setup_done = esp_timer_get_time();
    out->setup_us = hbprobe_elapsed_us(setup_start, setup_done);

    int64_t sync0 = esp_timer_get_time();
    if (tx_repeated_internal) {
        esp_cache_msync(internal, internal_chunk, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    } else {
        esp_cache_msync(psram_a, out->buffer_bytes, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    }
    if (!rx_repeated_internal && psram_b) {
        esp_cache_msync(psram_b, out->buffer_bytes,
                        ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_INVALIDATE);
    } else if (rx_repeated_internal) {
        esp_cache_msync(internal, internal_chunk,
                        ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_INVALIDATE);
    }
    int64_t sync1 = esp_timer_get_time();
    out->pre_sync_us = hbprobe_elapsed_us(sync0, sync1);

    hbprobe_psram_dma_ring_reset_owners(tx_link, out->tx_node_count);
    hbprobe_psram_dma_ring_reset_owners(rx_link, out->rx_node_count);
    int64_t active0 = esp_timer_get_time();
    ret = gdma_start(rx_chan, gdma_link_get_head_addr(rx_link));
    if (ret == ESP_OK) {
        ret = gdma_start(tx_chan, gdma_link_get_head_addr(tx_link));
    }
    if (ret != ESP_OK) {
        out->dma_error = (uint32_t)ret;
        goto done;
    }
    if (xSemaphoreTake(ctx.done_sem, pdMS_TO_TICKS(HBPROBE_PSRAM_DMA_RING_TIMEOUT_MS)) != pdTRUE) {
        out->timeout = 1U;
        out->dma_error = ESP_ERR_TIMEOUT;
    }
    int64_t active1 = esp_timer_get_time();
    out->active_us = hbprobe_elapsed_us(active0, active1);
    out->completed = ctx.completed;
    gdma_stop(tx_chan);
    gdma_stop(rx_chan);

    int64_t post0 = esp_timer_get_time();
    if (rx_repeated_internal) {
        esp_cache_msync(internal, internal_chunk, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    } else if (psram_b) {
        esp_cache_msync(psram_b, out->buffer_bytes, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    }
    int64_t post1 = esp_timer_get_time();
    out->post_sync_us = hbprobe_elapsed_us(post0, post1);
    out->bytes = out->buffer_bytes;
    out->external_payload_bytes =
        out->direction == HBPROBE_PSRAM_DMA_RING_DIRECTION_PSRAM_TO_PSRAM ?
        (uint64_t)out->buffer_bytes * 2ULL : out->buffer_bytes;

    if (verify && out->dma_error == 0U) {
        int64_t verify0 = esp_timer_get_time();
        out->verify_checks = 1U;
        if (out->direction == HBPROBE_PSRAM_DMA_RING_DIRECTION_PSRAM_TO_PSRAM) {
            if (memcmp(psram_b, psram_a, out->buffer_bytes) != 0) {
                out->verify_error = 1U;
            }
        } else if (out->direction == HBPROBE_PSRAM_DMA_RING_DIRECTION_INTERNAL_TO_PSRAM) {
            for (uint32_t off = 0; off < out->buffer_bytes; off += internal_chunk) {
                uint32_t len = out->buffer_bytes - off;
                if (len > internal_chunk) {
                    len = internal_chunk;
                }
                if (memcmp(psram_b + off, internal, len) != 0) {
                    out->verify_error = 2U;
                    break;
                }
            }
        } else {
            uint32_t last_off = out->buffer_bytes > internal_chunk ?
                out->buffer_bytes - internal_chunk : 0U;
            uint32_t len = out->buffer_bytes - last_off;
            if (memcmp(internal, psram_a + last_off, len) != 0) {
                out->verify_error = 3U;
            }
        }
        int64_t verify1 = esp_timer_get_time();
        out->verify_us = hbprobe_elapsed_us(verify0, verify1);
    }

done:
    if (ctx.done_sem) {
        vSemaphoreDelete(ctx.done_sem);
    }
    if (tx_link) {
        gdma_del_link_list(tx_link);
    }
    if (rx_link) {
        gdma_del_link_list(rx_link);
    }
    if (tx_chan) {
        gdma_disconnect(tx_chan);
        gdma_del_channel(tx_chan);
    }
    if (rx_chan) {
        gdma_disconnect(rx_chan);
        gdma_del_channel(rx_chan);
    }
    heap_caps_free(internal);
    heap_caps_free(psram_b);
    heap_caps_free(psram_a);
    out->psram_free_after = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    out->psram_largest_after =
        (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

typedef struct {
    SemaphoreHandle_t done_sem;
    volatile uint32_t completed;
} hbprobe_psram_dma2d_ctx_t;

typedef struct {
    intptr_t tx_desc_base_addr;
    intptr_t rx_desc_base_addr;
    dma2d_transfer_ability_t ability;
    hbprobe_psram_dma2d_ctx_t *ctx;
} hbprobe_psram_dma2d_m2m_config_t;

typedef struct {
    hbprobe_psram_dma2d_m2m_config_t config;
    dma2d_trans_config_t transaction;
    uint32_t transaction_placeholder;
} hbprobe_psram_dma2d_transaction_t;

static IRAM_ATTR bool hbprobe_psram_dma2d_done_cb(dma2d_channel_handle_t dma2d_chan,
                                                  dma2d_event_data_t *event_data,
                                                  void *user_data)
{
    (void)dma2d_chan;
    (void)event_data;
    hbprobe_psram_dma2d_transaction_t *transaction =
        (hbprobe_psram_dma2d_transaction_t *)user_data;
    hbprobe_psram_dma2d_ctx_t *ctx = transaction->config.ctx;
    BaseType_t high_task_wakeup = pdFALSE;
    ctx->completed++;
    xSemaphoreGiveFromISR(ctx->done_sem, &high_task_wakeup);
    return high_task_wakeup == pdTRUE;
}

static bool hbprobe_psram_dma2d_on_picked(uint32_t channel_num,
                                          const dma2d_trans_channel_info_t *dma2d_chans,
                                          void *user_config)
{
    if (channel_num != 2U || !dma2d_chans || !user_config) {
        return false;
    }
    hbprobe_psram_dma2d_transaction_t *transaction =
        (hbprobe_psram_dma2d_transaction_t *)user_config;
    dma2d_channel_handle_t tx_chan = NULL;
    dma2d_channel_handle_t rx_chan = NULL;
    for (uint32_t i = 0; i < channel_num; i++) {
        if (dma2d_chans[i].dir == DMA2D_CHANNEL_DIRECTION_TX) {
            tx_chan = dma2d_chans[i].chan;
        } else {
            rx_chan = dma2d_chans[i].chan;
        }
    }
    if (!tx_chan || !rx_chan) {
        return false;
    }

    dma2d_trigger_t trigger = {
        .periph = DMA2D_TRIG_PERIPH_M2M,
        .periph_sel_id = SOC_DMA2D_TRIG_PERIPH_M2M_TX,
    };
    dma2d_connect(tx_chan, &trigger);
    trigger.periph_sel_id = SOC_DMA2D_TRIG_PERIPH_M2M_RX;
    dma2d_connect(rx_chan, &trigger);

    dma2d_set_transfer_ability(tx_chan, &transaction->config.ability);
    dma2d_set_transfer_ability(rx_chan, &transaction->config.ability);

    dma2d_rx_event_callbacks_t rx_callbacks = {
        .on_recv_eof = hbprobe_psram_dma2d_done_cb,
    };
    dma2d_register_rx_event_callbacks(rx_chan, &rx_callbacks, transaction);
    dma2d_set_desc_addr(tx_chan, transaction->config.tx_desc_base_addr);
    dma2d_set_desc_addr(rx_chan, transaction->config.rx_desc_base_addr);
    dma2d_start(tx_chan);
    dma2d_start(rx_chan);
    return false;
}

static dma2d_descriptor_t *hbprobe_psram_dma2d_desc_at(uint8_t *base, uint32_t index)
{
    return (dma2d_descriptor_t *)(base + (index * CACHE_SYNC_LINE_SIZE));
}

static void hbprobe_psram_dma2d_init_desc(dma2d_descriptor_t *desc,
                                          dma2d_descriptor_t *next,
                                          void *buffer,
                                          uint32_t length,
                                          bool tx_eof)
{
    memset(desc, 0, sizeof(*desc));
    desc->vb_size = length & 0x3FFFU;
    desc->hb_length = length & 0x3FFFU;
    desc->va_size = (length >> 14) & 0x3FFFU;
    desc->ha_length = (length >> 14) & 0x3FFFU;
    desc->owner = DMA2D_DESCRIPTOR_BUFFER_OWNER_DMA;
    desc->suc_eof = tx_eof ? 1U : 0U;
    desc->dma2d_en = 0U;
    desc->mode = DMA2D_DESCRIPTOR_BLOCK_RW_MODE_SINGLE;
    desc->buffer = buffer;
    desc->next = next;
}

static uint32_t hbprobe_psram_dma2d_node_count(uint32_t total_bytes, uint32_t logical_chunk)
{
    if (logical_chunk == 0U || logical_chunk > total_bytes) {
        logical_chunk = total_bytes;
    }
    return (total_bytes + logical_chunk - 1U) / logical_chunk;
}

static void hbprobe_psram_dma2d_mount(uint8_t *desc_base,
                                      uint8_t *linear_buffer,
                                      uint8_t *repeat_buffer,
                                      uint32_t total_bytes,
                                      uint32_t logical_chunk,
                                      bool tx_desc,
                                      uint32_t node_count)
{
    if (logical_chunk == 0U || logical_chunk > total_bytes) {
        logical_chunk = total_bytes;
    }
    for (uint32_t i = 0, off = 0; i < node_count; i++, off += logical_chunk) {
        uint32_t len = total_bytes - off;
        if (len > logical_chunk) {
            len = logical_chunk;
        }
        uint8_t *buffer = linear_buffer ? linear_buffer + off : repeat_buffer;
        dma2d_descriptor_t *desc = hbprobe_psram_dma2d_desc_at(desc_base, i);
        dma2d_descriptor_t *next = (i + 1U) < node_count ?
            hbprobe_psram_dma2d_desc_at(desc_base, i + 1U) : NULL;
        hbprobe_psram_dma2d_init_desc(desc, next, buffer, len,
                                      tx_desc && ((i + 1U) == node_count));
    }
}

static void hbprobe_psram_dma2d_bench(uint32_t buffer_bytes, uint32_t iterations, bool verify,
                                      hbprobe_psram_dma_ring_bench_result_t *out)
{
    memset(out, 0, sizeof(*out));
    out->magic = HBPROBE_PSRAM_DMA2D_BENCH_MAGIC;
    out->version = 1;
    out->direction = (uint16_t)hbprobe_psram_dma_ring_normalize_direction(s_psram_dma_ring_direction);
    out->buffer_bytes = hbprobe_psram_bench_limit_buffer_bytes(buffer_bytes);
    out->iterations = iterations ? iterations : 1U;
    if (out->iterations > 1U) {
        out->iterations = 1U;
    }
    out->data_burst_bytes = hbprobe_psram_bench_normalize_dma_burst(s_psram_dma_ring_data_burst_bytes);
    out->descriptor_burst_enabled = 1U;
    out->link_items_in_psram = 0U;
    out->priority = 0U;
    out->weight = 0U;
    out->psram_free_before = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    out->psram_largest_before =
        (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    out->internal_free_before =
        (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    out->internal_largest_before =
        (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);

    const uint32_t psram_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_8BIT;
    const uint32_t internal_caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT;
    uint8_t *psram_a = NULL;
    uint8_t *psram_b = NULL;
    uint8_t *internal = NULL;
    uint8_t *tx_desc_base = NULL;
    uint8_t *rx_desc_base = NULL;
    dma2d_pool_handle_t pool = NULL;
    hbprobe_psram_dma2d_transaction_t *transaction = NULL;
    hbprobe_psram_dma2d_ctx_t ctx = {0};

    int64_t setup_start = esp_timer_get_time();

    psram_a = heap_caps_aligned_alloc(CACHE_SYNC_LINE_SIZE, out->buffer_bytes, psram_caps);
    if (!psram_a) {
        out->alloc_error = 1U;
        goto done;
    }
    if (out->direction == HBPROBE_PSRAM_DMA_RING_DIRECTION_PSRAM_TO_PSRAM ||
        out->direction == HBPROBE_PSRAM_DMA_RING_DIRECTION_INTERNAL_TO_PSRAM) {
        psram_b = heap_caps_aligned_alloc(CACHE_SYNC_LINE_SIZE, out->buffer_bytes, psram_caps);
        if (!psram_b) {
            out->alloc_error = 2U;
            goto done;
        }
    }

    uint32_t internal_chunk = HBPROBE_PSRAM_DMA_RING_MAX_INTERNAL_CHUNK_BYTES;
    if (internal_chunk > out->internal_largest_before) {
        internal_chunk = out->internal_largest_before & ~(CACHE_SYNC_LINE_SIZE - 1U);
    }
    while (internal_chunk >= HBPROBE_PSRAM_DMA_RING_MIN_INTERNAL_CHUNK_BYTES) {
        internal = heap_caps_aligned_alloc(CACHE_SYNC_LINE_SIZE, internal_chunk, internal_caps);
        if (internal) {
            break;
        }
        internal_chunk >>= 1;
        internal_chunk &= ~(CACHE_SYNC_LINE_SIZE - 1U);
    }
    if (!internal) {
        out->alloc_error |= 4U;
        goto done;
    }
    out->internal_chunk_bytes = internal_chunk;

    const bool tx_repeated_internal =
        out->direction == HBPROBE_PSRAM_DMA_RING_DIRECTION_INTERNAL_TO_PSRAM;
    const bool rx_repeated_internal =
        out->direction == HBPROBE_PSRAM_DMA_RING_DIRECTION_PSRAM_TO_INTERNAL;
    const uint32_t tx_logical_chunk = tx_repeated_internal ? internal_chunk : out->buffer_bytes;
    const uint32_t rx_logical_chunk = rx_repeated_internal ? internal_chunk : out->buffer_bytes;
    out->descriptor_payload_bytes = tx_logical_chunk;
    out->tx_node_count = hbprobe_psram_dma2d_node_count(out->buffer_bytes, tx_logical_chunk);
    out->rx_node_count = hbprobe_psram_dma2d_node_count(out->buffer_bytes, rx_logical_chunk);

    tx_desc_base = heap_caps_aligned_alloc(CACHE_SYNC_LINE_SIZE,
                                           out->tx_node_count * CACHE_SYNC_LINE_SIZE,
                                           internal_caps);
    rx_desc_base = heap_caps_aligned_alloc(CACHE_SYNC_LINE_SIZE,
                                           out->rx_node_count * CACHE_SYNC_LINE_SIZE,
                                           internal_caps);
    if (!tx_desc_base || !rx_desc_base) {
        out->alloc_error |= 8U;
        goto done;
    }

    out->src_addr_low = (uint32_t)(uintptr_t)psram_a;
    out->dst_addr_low = (uint32_t)(uintptr_t)(psram_b ? psram_b : internal);
    for (uint32_t i = 0; i < internal_chunk; i++) {
        internal[i] = (uint8_t)(0x5aU ^ i);
    }
    for (uint32_t i = 0; i < out->buffer_bytes; i++) {
        psram_a[i] = (uint8_t)(0xa5U ^ i);
    }
    if (psram_b) {
        memset(psram_b, 0, out->buffer_bytes);
    }

    uint8_t *tx_linear = tx_repeated_internal ? NULL : psram_a;
    uint8_t *tx_repeat = tx_repeated_internal ? internal : NULL;
    uint8_t *rx_linear = NULL;
    uint8_t *rx_repeat = NULL;
    if (rx_repeated_internal) {
        rx_repeat = internal;
    } else {
        rx_linear = psram_b;
    }
    hbprobe_psram_dma2d_mount(tx_desc_base, tx_linear, tx_repeat, out->buffer_bytes,
                              tx_logical_chunk, true, out->tx_node_count);
    hbprobe_psram_dma2d_mount(rx_desc_base, rx_linear, rx_repeat, out->buffer_bytes,
                              rx_logical_chunk, false, out->rx_node_count);

    dma2d_pool_config_t pool_config = {
        .pool_id = 0,
        .intr_priority = 0,
    };
    esp_err_t ret = dma2d_acquire_pool(&pool_config, &pool);
    if (ret != ESP_OK) {
        out->setup_error = (uint32_t)ret;
        goto done;
    }
    ctx.done_sem = xSemaphoreCreateBinary();
    if (!ctx.done_sem) {
        out->setup_error = ESP_ERR_NO_MEM;
        goto done;
    }
    transaction = heap_caps_calloc(1, sizeof(*transaction) + SIZEOF_DMA2D_TRANS_T, internal_caps);
    if (!transaction) {
        out->setup_error = ESP_ERR_NO_MEM;
        goto done;
    }
    transaction->config.tx_desc_base_addr = (intptr_t)tx_desc_base;
    transaction->config.rx_desc_base_addr = (intptr_t)rx_desc_base;
    transaction->config.ability = (dma2d_transfer_ability_t) {
        .desc_burst_en = true,
        .data_burst_length = out->data_burst_bytes,
        .access_ext_mem = true,
        .mb_size = DMA2D_MACRO_BLOCK_SIZE_NONE,
    };
    transaction->config.ctx = &ctx;
    transaction->transaction = (dma2d_trans_config_t) {
        .tx_channel_num = 1,
        .rx_channel_num = 1,
        .channel_flags = DMA2D_CHANNEL_FUNCTION_FLAG_SIBLING,
        .on_job_picked = hbprobe_psram_dma2d_on_picked,
        .user_config = transaction,
    };

    int64_t setup_done = esp_timer_get_time();
    out->setup_us = hbprobe_elapsed_us(setup_start, setup_done);

    int64_t sync0 = esp_timer_get_time();
    if (tx_repeated_internal) {
        esp_cache_msync(internal, internal_chunk, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    } else {
        esp_cache_msync(psram_a, out->buffer_bytes, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    }
    if (!rx_repeated_internal && psram_b) {
        esp_cache_msync(psram_b, out->buffer_bytes,
                        ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_INVALIDATE);
    } else if (rx_repeated_internal) {
        esp_cache_msync(internal, internal_chunk,
                        ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_INVALIDATE);
    }
    esp_cache_msync(tx_desc_base, out->tx_node_count * CACHE_SYNC_LINE_SIZE,
                    ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    esp_cache_msync(rx_desc_base, out->rx_node_count * CACHE_SYNC_LINE_SIZE,
                    ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    int64_t sync1 = esp_timer_get_time();
    out->pre_sync_us = hbprobe_elapsed_us(sync0, sync1);

    int64_t active0 = esp_timer_get_time();
    ret = dma2d_enqueue(pool, &transaction->transaction,
                        (dma2d_trans_t *)&transaction->transaction_placeholder);
    if (ret != ESP_OK) {
        out->dma_error = (uint32_t)ret;
        goto done;
    }
    if (xSemaphoreTake(ctx.done_sem, pdMS_TO_TICKS(HBPROBE_PSRAM_DMA_RING_TIMEOUT_MS)) != pdTRUE) {
        out->timeout = 1U;
        out->dma_error = ESP_ERR_TIMEOUT;
    }
    int64_t active1 = esp_timer_get_time();
    out->active_us = hbprobe_elapsed_us(active0, active1);
    out->completed = ctx.completed;

    int64_t post0 = esp_timer_get_time();
    if (rx_repeated_internal) {
        esp_cache_msync(internal, internal_chunk, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    } else if (psram_b) {
        esp_cache_msync(psram_b, out->buffer_bytes, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    }
    int64_t post1 = esp_timer_get_time();
    out->post_sync_us = hbprobe_elapsed_us(post0, post1);
    out->bytes = out->buffer_bytes;
    out->external_payload_bytes =
        out->direction == HBPROBE_PSRAM_DMA_RING_DIRECTION_PSRAM_TO_PSRAM ?
        (uint64_t)out->buffer_bytes * 2ULL : out->buffer_bytes;

    if (verify && out->dma_error == 0U) {
        int64_t verify0 = esp_timer_get_time();
        out->verify_checks = 1U;
        if (out->direction == HBPROBE_PSRAM_DMA_RING_DIRECTION_PSRAM_TO_PSRAM) {
            if (memcmp(psram_b, psram_a, out->buffer_bytes) != 0) {
                out->verify_error = 1U;
            }
        } else if (out->direction == HBPROBE_PSRAM_DMA_RING_DIRECTION_INTERNAL_TO_PSRAM) {
            for (uint32_t off = 0; off < out->buffer_bytes; off += internal_chunk) {
                uint32_t len = out->buffer_bytes - off;
                if (len > internal_chunk) {
                    len = internal_chunk;
                }
                if (memcmp(psram_b + off, internal, len) != 0) {
                    out->verify_error = 2U;
                    break;
                }
            }
        } else {
            uint32_t last_off = out->buffer_bytes > internal_chunk ?
                out->buffer_bytes - internal_chunk : 0U;
            uint32_t len = out->buffer_bytes - last_off;
            if (memcmp(internal, psram_a + last_off, len) != 0) {
                out->verify_error = 3U;
            }
        }
        int64_t verify1 = esp_timer_get_time();
        out->verify_us = hbprobe_elapsed_us(verify0, verify1);
    }

done:
    if (pool) {
        dma2d_release_pool(pool);
    }
    heap_caps_free(transaction);
    if (ctx.done_sem) {
        vSemaphoreDelete(ctx.done_sem);
    }
    heap_caps_free(rx_desc_base);
    heap_caps_free(tx_desc_base);
    heap_caps_free(internal);
    heap_caps_free(psram_b);
    heap_caps_free(psram_a);
    out->psram_free_after = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    out->psram_largest_after =
        (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
#endif

static void IRAM_ATTR hbprobe_gpio_toggle_bench(uint32_t loops)
{
    if (loops == 0U) {
        loops = 10000U;
    }

    const uint32_t mask = (1UL << (GPIO_NUM_32 - 32)) | (1UL << (GPIO_NUM_48 - 32));
    for (uint32_t i = 0; i < loops; i++) {
        GPIO.out1_w1ts.val = mask;
        GPIO.out1_w1tc.val = mask;
    }
}

#if HBPROBE_ENABLE_DEDICATED_IO_BENCHMARKS
#define HBPROBE_DEDIC_BENCH_DEFAULT_ITERATIONS 4096U
#define HBPROBE_DEDIC_BENCH_MAX_ITERATIONS 65535U
#define HBPROBE_DEDIC_BENCH_MODE_TOGGLE_SETCLR 0U
#define HBPROBE_DEDIC_BENCH_MODE_TOGGLE_WRITEALL 1U
#define HBPROBE_DEDIC_BENCH_MODE_READ_SETCLR 2U
#define HBPROBE_DEDIC_BENCH_MODE_READ_WRITEALL 3U
#define HBPROBE_DEDIC_BENCH_MODE_WRITE_WRITEALL 4U
#define HBPROBE_DEDIC_BENCH_MODE_WRITE_SETCLR_TRACK 5U
#define HBPROBE_DEDIC_BENCH_MODE_GPIO48_TOGGLE_SETCLR 6U
#define HBPROBE_DEDIC_VERIFY_MODE_NOP 20U
#define HBPROBE_DEDIC_VERIFY_MODE_CSR_SET 21U
#define HBPROBE_DEDIC_VERIFY_MODE_CSR_CLEAR 22U
#define HBPROBE_DEDIC_VERIFY_MODE_CSR_ALT 23U
#define HBPROBE_DEDIC_VERIFY_MODE_CSR_REG_ALT 24U
#define HBPROBE_DEDIC_VERIFY_MODE_CSRW_ALT 25U
#define HBPROBE_DEDIC_VERIFY_MODE_WRITE_MASK_ALT 26U
#define HBPROBE_DEDIC_VERIFY_MODE_FIRST HBPROBE_DEDIC_VERIFY_MODE_NOP
#define HBPROBE_DEDIC_VERIFY_MODE_LAST HBPROBE_DEDIC_VERIFY_MODE_WRITE_MASK_ALT
#define HBPROBE_DEDIC_VERIFY_OPT_GPIO48 BIT(8)
#define HBPROBE_DEDIC_VERIFY_OPT_MASK_SEL_SHIFT 9U
#define HBPROBE_DEDIC_VERIFY_OPT_MASK_SEL_MASK (3U << HBPROBE_DEDIC_VERIFY_OPT_MASK_SEL_SHIFT)
#define HBPROBE_DEDIC_VERIFY_OPT_UNROLL_SHIFT 11U
#define HBPROBE_DEDIC_VERIFY_OPT_UNROLL_MASK (7U << HBPROBE_DEDIC_VERIFY_OPT_UNROLL_SHIFT)
#define HBPROBE_DEDIC_VERIFY_OPT_FLASH BIT(14)
#define HBPROBE_DEDIC_VERIFY_OPT_SPM BIT(15)
#define HBPROBE_DEDIC_ALIGN_ITERATIONS 32768U
#define HBPROBE_DEDIC_ALIGN_PAD_MAX 31U
#define HBPROBE_DEDIC_BENCH_STATUS_INIT_FAIL BIT(0)
#define HBPROBE_DEDIC_BENCH_STATUS_NOT_ENABLED BIT(1)
#define HBPROBE_DEDIC_BENCH_STATUS_BAD_MODE BIT(2)
#define HBPROBE_DEDIC_BENCH_STATUS_RESTORE_FAIL BIT(3)

#define HBPROBE_DEDIC_BENCH_CSR_OUT "0x805"
#define HBPROBE_DEDIC_BENCH_CSR_IN  "0x804"

static inline void IRAM_ATTR hbprobe_dedic_bench_swclk_seti(void)
{
    asm volatile ("csrrsi x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", 1" ::: "memory");
}

static inline void IRAM_ATTR hbprobe_dedic_bench_swclk_clri(void)
{
    asm volatile ("csrrci x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", 1" ::: "memory");
}

static inline void IRAM_ATTR hbprobe_dedic_bench_swdio_seti(void)
{
    asm volatile ("csrrsi x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", 2" ::: "memory");
}

static inline void IRAM_ATTR hbprobe_dedic_bench_swdio_clri(void)
{
    asm volatile ("csrrci x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", 2" ::: "memory");
}

#define HBPROBE_DEDIC_BENCH_NOP_INST() \
    asm volatile ("addi x0, x0, 0" ::: "memory")

#define HBPROBE_DEDIC_BENCH_CSR_SETI_INST(mask_imm) \
    asm volatile ("csrrsi x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", " #mask_imm ::: "memory")

#define HBPROBE_DEDIC_BENCH_CSR_CLRI_INST(mask_imm) \
    asm volatile ("csrrci x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", " #mask_imm ::: "memory")

static inline void IRAM_ATTR hbprobe_dedic_bench_csr_set_reg(uint32_t mask)
{
    asm volatile ("csrrs x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", %0" :: "r"(mask) : "memory");
}

static inline void IRAM_ATTR hbprobe_dedic_bench_csr_clear_reg(uint32_t mask)
{
    asm volatile ("csrrc x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", %0" :: "r"(mask) : "memory");
}

static inline void IRAM_ATTR hbprobe_dedic_bench_write_all(uint32_t value)
{
    asm volatile ("csrw " HBPROBE_DEDIC_BENCH_CSR_OUT ", %0" :: "rK"(value) : "memory");
}

static inline uint32_t IRAM_ATTR hbprobe_dedic_bench_read_in(void)
{
    uint32_t value;
    asm volatile ("csrr %0, " HBPROBE_DEDIC_BENCH_CSR_IN : "=r"(value) :: "memory");
    return value;
}

#define HBPROBE_DEDIC_BENCH_REPEAT_1(stmt) do { stmt; } while (0)
#define HBPROBE_DEDIC_BENCH_REPEAT_2(stmt) do { stmt; stmt; } while (0)
#define HBPROBE_DEDIC_BENCH_REPEAT_4(stmt) do { stmt; stmt; stmt; stmt; } while (0)
#define HBPROBE_DEDIC_BENCH_REPEAT_8(stmt) do { \
    HBPROBE_DEDIC_BENCH_REPEAT_4(stmt);          \
    HBPROBE_DEDIC_BENCH_REPEAT_4(stmt);          \
} while (0)
#define HBPROBE_DEDIC_BENCH_REPEAT_16(stmt) do { \
    HBPROBE_DEDIC_BENCH_REPEAT_8(stmt);           \
    HBPROBE_DEDIC_BENCH_REPEAT_8(stmt);           \
} while (0)
#define HBPROBE_DEDIC_BENCH_REPEAT_32(stmt) do { \
    HBPROBE_DEDIC_BENCH_REPEAT_16(stmt);          \
    HBPROBE_DEDIC_BENCH_REPEAT_16(stmt);          \
} while (0)
#define HBPROBE_DEDIC_BENCH_REPEAT_64(stmt) do { \
    HBPROBE_DEDIC_BENCH_REPEAT_32(stmt);          \
    HBPROBE_DEDIC_BENCH_REPEAT_32(stmt);          \
} while (0)
#define HBPROBE_DEDIC_BENCH_REPEAT_128(stmt) do { \
    HBPROBE_DEDIC_BENCH_REPEAT_64(stmt);           \
    HBPROBE_DEDIC_BENCH_REPEAT_64(stmt);           \
} while (0)

#define HBPROBE_DEDIC_BENCH_RUN_UNROLLED(unroll, iterations, stmt) do { \
    switch (unroll) {                                                    \
    case 1:                                                              \
        for (uint32_t _i = 0; _i < (iterations); _i++) {                 \
            HBPROBE_DEDIC_BENCH_REPEAT_1(stmt);                          \
        }                                                                \
        break;                                                           \
    case 2:                                                              \
        for (uint32_t _i = 0; _i < (iterations); _i++) {                 \
            HBPROBE_DEDIC_BENCH_REPEAT_2(stmt);                          \
        }                                                                \
        break;                                                           \
    case 4:                                                              \
        for (uint32_t _i = 0; _i < (iterations); _i++) {                 \
            HBPROBE_DEDIC_BENCH_REPEAT_4(stmt);                          \
        }                                                                \
        break;                                                           \
    case 8:                                                              \
        for (uint32_t _i = 0; _i < (iterations); _i++) {                 \
            HBPROBE_DEDIC_BENCH_REPEAT_8(stmt);                          \
        }                                                                \
        break;                                                           \
    case 16:                                                             \
        for (uint32_t _i = 0; _i < (iterations); _i++) {                 \
            HBPROBE_DEDIC_BENCH_REPEAT_16(stmt);                         \
        }                                                                \
        break;                                                           \
    case 32:                                                             \
        for (uint32_t _i = 0; _i < (iterations); _i++) {                 \
            HBPROBE_DEDIC_BENCH_REPEAT_32(stmt);                         \
        }                                                                \
        break;                                                           \
    case 128:                                                            \
        for (uint32_t _i = 0; _i < (iterations); _i++) {                 \
            HBPROBE_DEDIC_BENCH_REPEAT_128(stmt);                        \
        }                                                                \
        break;                                                           \
    case 64:                                                             \
    default:                                                             \
        for (uint32_t _i = 0; _i < (iterations); _i++) {                 \
            HBPROBE_DEDIC_BENCH_REPEAT_64(stmt);                         \
        }                                                                \
        break;                                                           \
    }                                                                    \
} while (0)

#define HBPROBE_DEDIC_BENCH_RUN_ALT_UNROLLED(unroll, iterations, low_stmt, high_stmt) do { \
    switch (unroll) {                                                                      \
    case 1:                                                                                \
        for (uint32_t _i = 0; _i < (iterations); _i++) {                                   \
            low_stmt;                                                                       \
        }                                                                                  \
        break;                                                                             \
    case 2:                                                                                \
        for (uint32_t _i = 0; _i < (iterations); _i++) {                                   \
            low_stmt; high_stmt;                                                           \
        }                                                                                  \
        break;                                                                             \
    case 4:                                                                                \
        for (uint32_t _i = 0; _i < (iterations); _i++) {                                   \
            HBPROBE_DEDIC_BENCH_REPEAT_2(do { low_stmt; high_stmt; } while (0));           \
        }                                                                                  \
        break;                                                                             \
    case 8:                                                                                \
        for (uint32_t _i = 0; _i < (iterations); _i++) {                                   \
            HBPROBE_DEDIC_BENCH_REPEAT_4(do { low_stmt; high_stmt; } while (0));           \
        }                                                                                  \
        break;                                                                             \
    case 16:                                                                               \
        for (uint32_t _i = 0; _i < (iterations); _i++) {                                   \
            HBPROBE_DEDIC_BENCH_REPEAT_8(do { low_stmt; high_stmt; } while (0));           \
        }                                                                                  \
        break;                                                                             \
    case 32:                                                                               \
        for (uint32_t _i = 0; _i < (iterations); _i++) {                                   \
            HBPROBE_DEDIC_BENCH_REPEAT_16(do { low_stmt; high_stmt; } while (0));          \
        }                                                                                  \
        break;                                                                             \
    case 128:                                                                              \
        for (uint32_t _i = 0; _i < (iterations); _i++) {                                   \
            HBPROBE_DEDIC_BENCH_REPEAT_64(do { low_stmt; high_stmt; } while (0));          \
        }                                                                                  \
        break;                                                                             \
    case 64:                                                                               \
    default:                                                                               \
        for (uint32_t _i = 0; _i < (iterations); _i++) {                                   \
            HBPROBE_DEDIC_BENCH_REPEAT_32(do { low_stmt; high_stmt; } while (0));          \
        }                                                                                  \
        break;                                                                             \
    }                                                                                      \
} while (0)

#define HBPROBE_DEDIC_BENCH_TOGGLE_SETCLR_STEP() do { \
    hbprobe_dedic_bench_swclk_clri();                  \
    hbprobe_dedic_bench_swclk_seti();                  \
} while (0)

#define HBPROBE_DEDIC_BENCH_TOGGLE_WRITEALL_STEP(base) do { \
    hbprobe_dedic_bench_write_all((base) & ~HBPROBE_DEDIC_SWCLK_MASK); \
    hbprobe_dedic_bench_write_all((base) | HBPROBE_DEDIC_SWCLK_MASK);  \
} while (0)

#define HBPROBE_DEDIC_BENCH_READ_SETCLR_STEP(checksum) do { \
    hbprobe_dedic_bench_swclk_clri();                       \
    (checksum) += (hbprobe_dedic_bench_read_in() >> HBPROBE_DEDIC_SWDIO_CH) & 1U; \
    hbprobe_dedic_bench_swclk_seti();                       \
} while (0)

#define HBPROBE_DEDIC_BENCH_READ_WRITEALL_STEP(base, checksum) do { \
    hbprobe_dedic_bench_write_all((base) & ~HBPROBE_DEDIC_SWCLK_MASK); \
    (checksum) += (hbprobe_dedic_bench_read_in() >> HBPROBE_DEDIC_SWDIO_CH) & 1U; \
    hbprobe_dedic_bench_write_all((base) | HBPROBE_DEDIC_SWCLK_MASK);  \
} while (0)

#define HBPROBE_DEDIC_BENCH_WRITEALL_BIT(index, base, pattern) do { \
    const uint32_t _swdio = (((pattern) >> (index)) & 1U) ? HBPROBE_DEDIC_SWDIO_MASK : 0U; \
    const uint32_t _low = ((base) & ~HBPROBE_DEDIC_SWCLK_MASK & ~HBPROBE_DEDIC_SWDIO_MASK) | _swdio; \
    hbprobe_dedic_bench_write_all(_low);                           \
    hbprobe_dedic_bench_write_all(_low | HBPROBE_DEDIC_SWCLK_MASK); \
} while (0)

#define HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(index, pattern, level) do { \
    const uint32_t _swdio = ((pattern) >> (index)) & 1U;                  \
    if (_swdio != (level)) {                                              \
        if (_swdio) {                                                     \
            hbprobe_dedic_bench_swdio_seti();                             \
        } else {                                                          \
            hbprobe_dedic_bench_swdio_clri();                             \
        }                                                                 \
        (level) = _swdio;                                                 \
    }                                                                     \
    hbprobe_dedic_bench_swclk_clri();                                     \
    hbprobe_dedic_bench_swclk_seti();                                     \
} while (0)

#define HBPROBE_DEDIC_BENCH_WRITEALL_32(base, pattern) do { \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(0, base, pattern);      \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(1, base, pattern);      \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(2, base, pattern);      \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(3, base, pattern);      \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(4, base, pattern);      \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(5, base, pattern);      \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(6, base, pattern);      \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(7, base, pattern);      \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(8, base, pattern);      \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(9, base, pattern);      \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(10, base, pattern);     \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(11, base, pattern);     \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(12, base, pattern);     \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(13, base, pattern);     \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(14, base, pattern);     \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(15, base, pattern);     \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(16, base, pattern);     \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(17, base, pattern);     \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(18, base, pattern);     \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(19, base, pattern);     \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(20, base, pattern);     \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(21, base, pattern);     \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(22, base, pattern);     \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(23, base, pattern);     \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(24, base, pattern);     \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(25, base, pattern);     \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(26, base, pattern);     \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(27, base, pattern);     \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(28, base, pattern);     \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(29, base, pattern);     \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(30, base, pattern);     \
    HBPROBE_DEDIC_BENCH_WRITEALL_BIT(31, base, pattern);     \
} while (0)

#define HBPROBE_DEDIC_BENCH_SETCLR_TRACK_32(pattern, level) do { \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(0, pattern, level);      \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(1, pattern, level);      \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(2, pattern, level);      \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(3, pattern, level);      \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(4, pattern, level);      \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(5, pattern, level);      \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(6, pattern, level);      \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(7, pattern, level);      \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(8, pattern, level);      \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(9, pattern, level);      \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(10, pattern, level);     \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(11, pattern, level);     \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(12, pattern, level);     \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(13, pattern, level);     \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(14, pattern, level);     \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(15, pattern, level);     \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(16, pattern, level);     \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(17, pattern, level);     \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(18, pattern, level);     \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(19, pattern, level);     \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(20, pattern, level);     \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(21, pattern, level);     \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(22, pattern, level);     \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(23, pattern, level);     \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(24, pattern, level);     \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(25, pattern, level);     \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(26, pattern, level);     \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(27, pattern, level);     \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(28, pattern, level);     \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(29, pattern, level);     \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(30, pattern, level);     \
    HBPROBE_DEDIC_BENCH_SETCLR_TRACK_BIT(31, pattern, level);     \
} while (0)

static uint32_t hbprobe_dedic_verify_unroll_from_mode(uint32_t encoded_mode)
{
    const uint32_t code = (encoded_mode & HBPROBE_DEDIC_VERIFY_OPT_UNROLL_MASK) >>
                          HBPROBE_DEDIC_VERIFY_OPT_UNROLL_SHIFT;
    return 1U << code;
}

static uint32_t hbprobe_dedic_verify_mask_from_mode(uint32_t encoded_mode)
{
    const uint32_t mask_sel = (encoded_mode & HBPROBE_DEDIC_VERIFY_OPT_MASK_SEL_MASK) >>
                              HBPROBE_DEDIC_VERIFY_OPT_MASK_SEL_SHIFT;
    switch (mask_sel) {
    case 1:
        return 0x3U;
    case 2:
        return 0xFU;
    case 0:
    default:
        return 0x1U;
    }
}

static uint32_t hbprobe_dedic_verify_gpio_output_enabled(uint32_t gpio)
{
    if (gpio < 32U) {
        return (GPIO.enable.val >> gpio) & 1U;
    }
    return (GPIO.enable1.val >> (gpio - 32U)) & 1U;
}

static void hbprobe_dedic_verify_fill_gpio_info(hbprobe_dedic_io_bench_info_t *info, uint32_t gpio)
{
    info->bench_gpio = gpio;
    info->swclk_out_sel = GPIO.func_out_sel_cfg[gpio].out_sel;
    info->swclk_output_enabled = hbprobe_dedic_verify_gpio_output_enabled(gpio);
    if (gpio == (uint32_t)PIN_SWCLK_GPIO) {
        info->swdio_out_sel = GPIO.func_out_sel_cfg[PIN_SWDIO_GPIO].out_sel;
        info->swdio_output_enabled = hbprobe_dedic_verify_gpio_output_enabled(PIN_SWDIO_GPIO);
    } else {
        info->swdio_out_sel = 0U;
        info->swdio_output_enabled = 0U;
    }
}

#define HBPROBE_DEDIC_VERIFY_RUN_MASKED(mask_imm, mode, unroll, iterations, base_high, checksum) do { \
    switch (mode) {                                                                                   \
    case HBPROBE_DEDIC_VERIFY_MODE_CSR_SET:                                                           \
        HBPROBE_DEDIC_BENCH_RUN_UNROLLED(unroll, iterations,                                      \
                                         HBPROBE_DEDIC_BENCH_CSR_SETI_INST(mask_imm));                \
        break;                                                                                        \
    case HBPROBE_DEDIC_VERIFY_MODE_CSR_CLEAR:                                                         \
        HBPROBE_DEDIC_BENCH_RUN_UNROLLED(unroll, iterations,                                      \
                                         HBPROBE_DEDIC_BENCH_CSR_CLRI_INST(mask_imm));                \
        break;                                                                                        \
    case HBPROBE_DEDIC_VERIFY_MODE_CSR_ALT:                                                           \
        HBPROBE_DEDIC_BENCH_RUN_ALT_UNROLLED(unroll, iterations,                                  \
                                             HBPROBE_DEDIC_BENCH_CSR_CLRI_INST(mask_imm),             \
                                             HBPROBE_DEDIC_BENCH_CSR_SETI_INST(mask_imm));            \
        break;                                                                                        \
    case HBPROBE_DEDIC_VERIFY_MODE_CSR_REG_ALT:                                                       \
        HBPROBE_DEDIC_BENCH_RUN_ALT_UNROLLED(unroll, iterations,                                  \
                                             hbprobe_dedic_bench_csr_clear_reg(mask_imm),             \
                                             hbprobe_dedic_bench_csr_set_reg(mask_imm));              \
        break;                                                                                        \
    case HBPROBE_DEDIC_VERIFY_MODE_CSRW_ALT:                                                          \
        HBPROBE_DEDIC_BENCH_RUN_ALT_UNROLLED(unroll, iterations,                                  \
                                             hbprobe_dedic_bench_write_all((base_high) & ~(mask_imm)), \
                                             hbprobe_dedic_bench_write_all((base_high) | (mask_imm))); \
        break;                                                                                        \
    case HBPROBE_DEDIC_VERIFY_MODE_WRITE_MASK_ALT:                                                    \
        HBPROBE_DEDIC_BENCH_RUN_ALT_UNROLLED(unroll, iterations,                                  \
                                             hbprobe_dedicated_write_mask((mask_imm), 0U),             \
                                             hbprobe_dedicated_write_mask((mask_imm), (mask_imm)));    \
        break;                                                                                        \
    default:                                                                                          \
        (checksum) = 0xBAD00000U | (mode);                                                            \
        break;                                                                                        \
    }                                                                                                 \
} while (0)

#define HBPROBE_DEDIC_VERIFY_STR2(x) #x
#define HBPROBE_DEDIC_VERIFY_STR(x) HBPROBE_DEDIC_VERIFY_STR2(x)

#define HBPROBE_DEDIC_VERIFY_DEFINE_SIMPLE_LOOP(name, body) \
static uint32_t NOINLINE_ATTR name(uint32_t iterations) \
{ \
    uint32_t start = esp_cpu_get_cycle_count(); \
    asm volatile ( \
        "1:\n" \
        body \
        "addi %0, %0, -1\n" \
        "bnez %0, 1b\n" \
        : "+r"(iterations) \
        : \
        : "memory"); \
    return esp_cpu_get_cycle_count() - start; \
}

#define HBPROBE_DEDIC_VERIFY_DEFINE_SIMPLE_LOOP_IRAM(name, body) \
static uint32_t IRAM_ATTR NOINLINE_ATTR name(uint32_t iterations) \
{ \
    uint32_t start = esp_cpu_get_cycle_count(); \
    asm volatile ( \
        "1:\n" \
        body \
        "addi %0, %0, -1\n" \
        "bnez %0, 1b\n" \
        : "+r"(iterations) \
        : \
        : "memory"); \
    return esp_cpu_get_cycle_count() - start; \
}

#define HBPROBE_DEDIC_VERIFY_DEFINE_SIMPLE_LOOP_SPM(name, body) \
static uint32_t SPM_IRAM_ATTR NOINLINE_ATTR name(uint32_t iterations) \
{ \
    uint32_t start = esp_cpu_get_cycle_count(); \
    asm volatile ( \
        "1:\n" \
        body \
        "addi %0, %0, -1\n" \
        "bnez %0, 1b\n" \
        : "+r"(iterations) \
        : \
        : "memory"); \
    return esp_cpu_get_cycle_count() - start; \
}

#define HBPROBE_DEDIC_VERIFY_DEFINE_ALT_IMM_LOOP(name, mask_imm, pairs) \
static uint32_t NOINLINE_ATTR name(uint32_t iterations) \
{ \
    uint32_t start = esp_cpu_get_cycle_count(); \
    asm volatile ( \
        "1:\n" \
        ".rept " HBPROBE_DEDIC_VERIFY_STR(pairs) "\n" \
        "csrrci x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", " HBPROBE_DEDIC_VERIFY_STR(mask_imm) "\n" \
        "csrrsi x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", " HBPROBE_DEDIC_VERIFY_STR(mask_imm) "\n" \
        ".endr\n" \
        "addi %0, %0, -1\n" \
        "bnez %0, 1b\n" \
        : "+r"(iterations) \
        : \
        : "memory"); \
    return esp_cpu_get_cycle_count() - start; \
}

#define HBPROBE_DEDIC_VERIFY_DEFINE_ALT_IMM_LOOP_IRAM(name, mask_imm, pairs) \
static uint32_t IRAM_ATTR NOINLINE_ATTR name(uint32_t iterations) \
{ \
    uint32_t start = esp_cpu_get_cycle_count(); \
    asm volatile ( \
        "1:\n" \
        ".rept " HBPROBE_DEDIC_VERIFY_STR(pairs) "\n" \
        "csrrci x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", " HBPROBE_DEDIC_VERIFY_STR(mask_imm) "\n" \
        "csrrsi x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", " HBPROBE_DEDIC_VERIFY_STR(mask_imm) "\n" \
        ".endr\n" \
        "addi %0, %0, -1\n" \
        "bnez %0, 1b\n" \
        : "+r"(iterations) \
        : \
        : "memory"); \
    return esp_cpu_get_cycle_count() - start; \
}

#define HBPROBE_DEDIC_VERIFY_DEFINE_ALT_IMM_LOOP_SPM(name, mask_imm, pairs) \
static uint32_t SPM_IRAM_ATTR NOINLINE_ATTR name(uint32_t iterations) \
{ \
    uint32_t start = esp_cpu_get_cycle_count(); \
    asm volatile ( \
        "1:\n" \
        ".rept " HBPROBE_DEDIC_VERIFY_STR(pairs) "\n" \
        "csrrci x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", " HBPROBE_DEDIC_VERIFY_STR(mask_imm) "\n" \
        "csrrsi x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", " HBPROBE_DEDIC_VERIFY_STR(mask_imm) "\n" \
        ".endr\n" \
        "addi %0, %0, -1\n" \
        "bnez %0, 1b\n" \
        : "+r"(iterations) \
        : \
        : "memory"); \
    return esp_cpu_get_cycle_count() - start; \
}

HBPROBE_DEDIC_VERIFY_DEFINE_SIMPLE_LOOP_IRAM(
    hbprobe_dedic_verify_loop_nop64,
    ".rept 64\n"
    "addi x0, x0, 0\n"
    ".endr\n")

HBPROBE_DEDIC_VERIFY_DEFINE_SIMPLE_LOOP_IRAM(
    hbprobe_dedic_verify_loop_csr_set64_1,
    ".rept 64\n"
    "csrrsi x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", 1\n"
    ".endr\n")

HBPROBE_DEDIC_VERIFY_DEFINE_SIMPLE_LOOP_IRAM(
    hbprobe_dedic_verify_loop_csr_clear64_1,
    ".rept 64\n"
    "csrrci x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", 1\n"
    ".endr\n")

HBPROBE_DEDIC_VERIFY_DEFINE_SIMPLE_LOOP_IRAM(
    hbprobe_dedic_verify_loop_csr_alt1_1,
    "csrrci x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", 1\n")

HBPROBE_DEDIC_VERIFY_DEFINE_ALT_IMM_LOOP_IRAM(hbprobe_dedic_verify_loop_csr_alt2_1, 1, 1)
HBPROBE_DEDIC_VERIFY_DEFINE_ALT_IMM_LOOP_IRAM(hbprobe_dedic_verify_loop_csr_alt4_1, 1, 2)
HBPROBE_DEDIC_VERIFY_DEFINE_ALT_IMM_LOOP_IRAM(hbprobe_dedic_verify_loop_csr_alt8_1, 1, 4)
HBPROBE_DEDIC_VERIFY_DEFINE_ALT_IMM_LOOP_IRAM(hbprobe_dedic_verify_loop_csr_alt16_1, 1, 8)
HBPROBE_DEDIC_VERIFY_DEFINE_ALT_IMM_LOOP_IRAM(hbprobe_dedic_verify_loop_csr_alt32_1, 1, 16)
HBPROBE_DEDIC_VERIFY_DEFINE_ALT_IMM_LOOP_IRAM(hbprobe_dedic_verify_loop_csr_alt64_1, 1, 32)
HBPROBE_DEDIC_VERIFY_DEFINE_ALT_IMM_LOOP_IRAM(hbprobe_dedic_verify_loop_csr_alt128_1, 1, 64)
HBPROBE_DEDIC_VERIFY_DEFINE_ALT_IMM_LOOP_IRAM(hbprobe_dedic_verify_loop_csr_alt64_3, 3, 32)
HBPROBE_DEDIC_VERIFY_DEFINE_ALT_IMM_LOOP_IRAM(hbprobe_dedic_verify_loop_csr_alt64_15, 15, 32)

HBPROBE_DEDIC_VERIFY_DEFINE_SIMPLE_LOOP_SPM(
    hbprobe_dedic_verify_loop_spm_nop64,
    ".rept 64\n"
    "addi x0, x0, 0\n"
    ".endr\n")

HBPROBE_DEDIC_VERIFY_DEFINE_SIMPLE_LOOP_SPM(
    hbprobe_dedic_verify_loop_spm_csr_set64_1,
    ".rept 64\n"
    "csrrsi x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", 1\n"
    ".endr\n")

HBPROBE_DEDIC_VERIFY_DEFINE_SIMPLE_LOOP_SPM(
    hbprobe_dedic_verify_loop_spm_csr_clear64_1,
    ".rept 64\n"
    "csrrci x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", 1\n"
    ".endr\n")

HBPROBE_DEDIC_VERIFY_DEFINE_SIMPLE_LOOP_SPM(
    hbprobe_dedic_verify_loop_spm_csr_alt1_1,
    "csrrci x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", 1\n")

HBPROBE_DEDIC_VERIFY_DEFINE_ALT_IMM_LOOP_SPM(hbprobe_dedic_verify_loop_spm_csr_alt2_1, 1, 1)
HBPROBE_DEDIC_VERIFY_DEFINE_ALT_IMM_LOOP_SPM(hbprobe_dedic_verify_loop_spm_csr_alt4_1, 1, 2)
HBPROBE_DEDIC_VERIFY_DEFINE_ALT_IMM_LOOP_SPM(hbprobe_dedic_verify_loop_spm_csr_alt8_1, 1, 4)
HBPROBE_DEDIC_VERIFY_DEFINE_ALT_IMM_LOOP_SPM(hbprobe_dedic_verify_loop_spm_csr_alt16_1, 1, 8)
HBPROBE_DEDIC_VERIFY_DEFINE_ALT_IMM_LOOP_SPM(hbprobe_dedic_verify_loop_spm_csr_alt32_1, 1, 16)
HBPROBE_DEDIC_VERIFY_DEFINE_ALT_IMM_LOOP_SPM(hbprobe_dedic_verify_loop_spm_csr_alt64_1, 1, 32)
HBPROBE_DEDIC_VERIFY_DEFINE_ALT_IMM_LOOP_SPM(hbprobe_dedic_verify_loop_spm_csr_alt128_1, 1, 64)
HBPROBE_DEDIC_VERIFY_DEFINE_ALT_IMM_LOOP_SPM(hbprobe_dedic_verify_loop_spm_csr_alt64_3, 3, 32)
HBPROBE_DEDIC_VERIFY_DEFINE_ALT_IMM_LOOP_SPM(hbprobe_dedic_verify_loop_spm_csr_alt64_15, 15, 32)

static uint32_t IRAM_ATTR NOINLINE_ATTR hbprobe_dedic_verify_loop_csr_reg_alt64(uint32_t iterations,
                                                                                uint32_t edge_mask)
{
    uint32_t start = esp_cpu_get_cycle_count();
    asm volatile (
        "1:\n"
        ".rept 32\n"
        "csrrc x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", %1\n"
        "csrrs x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", %1\n"
        ".endr\n"
        "addi %0, %0, -1\n"
        "bnez %0, 1b\n"
        : "+r"(iterations)
        : "r"(edge_mask)
        : "memory");
    return esp_cpu_get_cycle_count() - start;
}

static uint32_t SPM_IRAM_ATTR NOINLINE_ATTR hbprobe_dedic_verify_loop_spm_csr_reg_alt64(uint32_t iterations,
                                                                                        uint32_t edge_mask)
{
    uint32_t start = esp_cpu_get_cycle_count();
    asm volatile (
        "1:\n"
        ".rept 32\n"
        "csrrc x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", %1\n"
        "csrrs x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", %1\n"
        ".endr\n"
        "addi %0, %0, -1\n"
        "bnez %0, 1b\n"
        : "+r"(iterations)
        : "r"(edge_mask)
        : "memory");
    return esp_cpu_get_cycle_count() - start;
}

static uint32_t IRAM_ATTR NOINLINE_ATTR hbprobe_dedic_verify_loop_csrw_alt64(uint32_t iterations,
                                                                             uint32_t edge_mask,
                                                                             uint32_t base_high)
{
    const uint32_t low = base_high & ~edge_mask;
    const uint32_t high = base_high | edge_mask;
    uint32_t start = esp_cpu_get_cycle_count();
    asm volatile (
        "1:\n"
        ".rept 32\n"
        "csrw " HBPROBE_DEDIC_BENCH_CSR_OUT ", %1\n"
        "csrw " HBPROBE_DEDIC_BENCH_CSR_OUT ", %2\n"
        ".endr\n"
        "addi %0, %0, -1\n"
        "bnez %0, 1b\n"
        : "+r"(iterations)
        : "r"(low), "r"(high)
        : "memory");
    return esp_cpu_get_cycle_count() - start;
}

static uint32_t SPM_IRAM_ATTR NOINLINE_ATTR hbprobe_dedic_verify_loop_spm_csrw_alt64(uint32_t iterations,
                                                                                     uint32_t edge_mask,
                                                                                     uint32_t base_high)
{
    const uint32_t low = base_high & ~edge_mask;
    const uint32_t high = base_high | edge_mask;
    uint32_t start = esp_cpu_get_cycle_count();
    asm volatile (
        "1:\n"
        ".rept 32\n"
        "csrw " HBPROBE_DEDIC_BENCH_CSR_OUT ", %1\n"
        "csrw " HBPROBE_DEDIC_BENCH_CSR_OUT ", %2\n"
        ".endr\n"
        "addi %0, %0, -1\n"
        "bnez %0, 1b\n"
        : "+r"(iterations)
        : "r"(low), "r"(high)
        : "memory");
    return esp_cpu_get_cycle_count() - start;
}

static uint32_t IRAM_ATTR NOINLINE_ATTR hbprobe_dedic_verify_loop_write_mask_alt64(uint32_t iterations,
                                                                                   uint32_t edge_mask)
{
    uint32_t start = esp_cpu_get_cycle_count();
    asm volatile (
        "1:\n"
        ".rept 32\n"
        "csrrs x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", x0\n"
        "csrrc x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", %1\n"
        "csrrs x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", %1\n"
        "csrrc x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", x0\n"
        ".endr\n"
        "addi %0, %0, -1\n"
        "bnez %0, 1b\n"
        : "+r"(iterations)
        : "r"(edge_mask)
        : "memory");
    return esp_cpu_get_cycle_count() - start;
}

static uint32_t SPM_IRAM_ATTR NOINLINE_ATTR hbprobe_dedic_verify_loop_spm_write_mask_alt64(uint32_t iterations,
                                                                                           uint32_t edge_mask)
{
    uint32_t start = esp_cpu_get_cycle_count();
    asm volatile (
        "1:\n"
        ".rept 32\n"
        "csrrs x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", x0\n"
        "csrrc x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", %1\n"
        "csrrs x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", %1\n"
        "csrrc x0, " HBPROBE_DEDIC_BENCH_CSR_OUT ", x0\n"
        ".endr\n"
        "addi %0, %0, -1\n"
        "bnez %0, 1b\n"
        : "+r"(iterations)
        : "r"(edge_mask)
        : "memory");
    return esp_cpu_get_cycle_count() - start;
}

typedef void (*hbprobe_dedic_align_exec_fn_t)(uint32_t iterations, uint32_t low, uint32_t high);

#define HBPROBE_DEDIC_ALIGN_CODE_BYTES 512U
#define HBPROBE_RV_REG_A0 10U
#define HBPROBE_RV_REG_A1 11U
#define HBPROBE_RV_REG_A2 12U
#define HBPROBE_RV_OPCODE_SYSTEM 0x73U
#define HBPROBE_RV_OPCODE_OP_IMM 0x13U
#define HBPROBE_RV_OPCODE_BRANCH 0x63U
#define HBPROBE_RV_CSR_FUNCT3_CSRRW 1U
#define HBPROBE_RV_CSR_FUNCT3_CSRRSI 6U
#define HBPROBE_RV_CSR_FUNCT3_CSRRCI 7U

static uint32_t *s_hbprobe_dedic_align_code;
static size_t s_hbprobe_dedic_align_code_bytes;

static inline uint32_t hbprobe_rv_nop(void)
{
    return 0x00000013U;
}

static inline uint32_t hbprobe_rv_ret(void)
{
    return 0x00008067U;
}

static inline uint32_t hbprobe_rv_csr_imm(uint32_t funct3, uint32_t zimm)
{
    return (0x805U << 20) |
           ((zimm & 0x1FU) << 15) |
           ((funct3 & 0x7U) << 12) |
           HBPROBE_RV_OPCODE_SYSTEM;
}

static inline uint32_t hbprobe_rv_csr_reg(uint32_t funct3, uint32_t rs1)
{
    return (0x805U << 20) |
           ((rs1 & 0x1FU) << 15) |
           ((funct3 & 0x7U) << 12) |
           HBPROBE_RV_OPCODE_SYSTEM;
}

static inline uint32_t hbprobe_rv_addi(uint32_t rd, uint32_t rs1, int32_t imm)
{
    return (((uint32_t)imm & 0xFFFU) << 20) |
           ((rs1 & 0x1FU) << 15) |
           ((rd & 0x1FU) << 7) |
           HBPROBE_RV_OPCODE_OP_IMM;
}

static inline uint32_t hbprobe_rv_bne(uint32_t rs1, uint32_t rs2, int32_t offset)
{
    const uint32_t imm = (uint32_t)offset;
    return (((imm >> 12) & 0x1U) << 31) |
           (((imm >> 5) & 0x3FU) << 25) |
           ((rs2 & 0x1FU) << 20) |
           ((rs1 & 0x1FU) << 15) |
           (1U << 12) |
           (((imm >> 1) & 0xFU) << 8) |
           (((imm >> 11) & 0x1U) << 7) |
           HBPROBE_RV_OPCODE_BRANCH;
}

static esp_err_t hbprobe_dedic_align_ensure_code_buffer(void)
{
    if (s_hbprobe_dedic_align_code != NULL) {
        return ESP_OK;
    }
    s_hbprobe_dedic_align_code = (uint32_t *)heap_caps_aligned_alloc(
        64U, HBPROBE_DEDIC_ALIGN_CODE_BYTES, MALLOC_CAP_EXEC | MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (s_hbprobe_dedic_align_code == NULL) {
        s_hbprobe_dedic_align_code = (uint32_t *)heap_caps_aligned_alloc(
            64U, HBPROBE_DEDIC_ALIGN_CODE_BYTES, MALLOC_CAP_EXEC | MALLOC_CAP_INTERNAL);
    }
    if (s_hbprobe_dedic_align_code == NULL) {
        s_hbprobe_dedic_align_code_bytes = 0U;
        return ESP_ERR_NO_MEM;
    }
    s_hbprobe_dedic_align_code_bytes = HBPROBE_DEDIC_ALIGN_CODE_BYTES;
    return ESP_OK;
}

static esp_err_t hbprobe_dedic_align_generate_code(uint32_t raw_mode,
                                                   uint32_t edge_mask,
                                                   uint32_t padding,
                                                   uintptr_t *first_csr_addr)
{
    if (padding > HBPROBE_DEDIC_ALIGN_PAD_MAX ||
        hbprobe_dedic_align_ensure_code_buffer() != ESP_OK) {
        return ESP_ERR_INVALID_ARG;
    }

    uint32_t *code = s_hbprobe_dedic_align_code;
    size_t idx = 0U;
    for (uint32_t i = 0; i < padding; i++) {
        code[idx++] = hbprobe_rv_nop();
    }
    const size_t loop_idx = idx;

    switch (raw_mode) {
    case HBPROBE_DEDIC_VERIFY_MODE_CSR_SET:
        for (uint32_t i = 0; i < 64U; i++) {
            code[idx++] = hbprobe_rv_csr_imm(HBPROBE_RV_CSR_FUNCT3_CSRRSI, 1U);
        }
        break;
    case HBPROBE_DEDIC_VERIFY_MODE_CSR_CLEAR:
        for (uint32_t i = 0; i < 64U; i++) {
            code[idx++] = hbprobe_rv_csr_imm(HBPROBE_RV_CSR_FUNCT3_CSRRCI, 1U);
        }
        break;
    case HBPROBE_DEDIC_VERIFY_MODE_CSR_ALT:
        if (edge_mask != 0x1U && edge_mask != 0x3U && edge_mask != 0xFU) {
            return ESP_ERR_INVALID_ARG;
        }
        for (uint32_t i = 0; i < 32U; i++) {
            code[idx++] = hbprobe_rv_csr_imm(HBPROBE_RV_CSR_FUNCT3_CSRRCI, edge_mask);
            code[idx++] = hbprobe_rv_csr_imm(HBPROBE_RV_CSR_FUNCT3_CSRRSI, edge_mask);
        }
        break;
    case HBPROBE_DEDIC_VERIFY_MODE_CSRW_ALT:
        for (uint32_t i = 0; i < 32U; i++) {
            code[idx++] = hbprobe_rv_csr_reg(HBPROBE_RV_CSR_FUNCT3_CSRRW, HBPROBE_RV_REG_A1);
            code[idx++] = hbprobe_rv_csr_reg(HBPROBE_RV_CSR_FUNCT3_CSRRW, HBPROBE_RV_REG_A2);
        }
        break;
    default:
        return ESP_ERR_INVALID_ARG;
    }

    code[idx++] = hbprobe_rv_addi(HBPROBE_RV_REG_A0, HBPROBE_RV_REG_A0, -1);
    const size_t branch_idx = idx;
    const int32_t branch_offset = (int32_t)((intptr_t)loop_idx - (intptr_t)branch_idx) * 4;
    code[idx++] = hbprobe_rv_bne(HBPROBE_RV_REG_A0, 0U, branch_offset);
    code[idx++] = hbprobe_rv_ret();

    if ((idx * sizeof(uint32_t)) > s_hbprobe_dedic_align_code_bytes) {
        return ESP_ERR_NO_MEM;
    }
    for (size_t i = idx; i < (s_hbprobe_dedic_align_code_bytes / sizeof(uint32_t)); i++) {
        code[i] = hbprobe_rv_nop();
    }

    esp_err_t ret = esp_cache_msync(code, s_hbprobe_dedic_align_code_bytes,
                                    ESP_CACHE_MSYNC_FLAG_DIR_C2M |
                                    ESP_CACHE_MSYNC_FLAG_TYPE_DATA |
                                    ESP_CACHE_MSYNC_FLAG_INVALIDATE);
    if (ret != ESP_OK && ret != ESP_ERR_NOT_SUPPORTED) {
        return ret;
    }
    ret = esp_cache_msync(code, s_hbprobe_dedic_align_code_bytes,
                          ESP_CACHE_MSYNC_FLAG_DIR_M2C |
                          ESP_CACHE_MSYNC_FLAG_TYPE_INST);
    if (ret != ESP_OK && ret != ESP_ERR_NOT_SUPPORTED) {
        return ret;
    }

    *first_csr_addr = (uintptr_t)&code[loop_idx];
    return ESP_OK;
}

static uint32_t IRAM_ATTR NOINLINE_ATTR hbprobe_dedic_align_hot_iram(hbprobe_dedic_align_exec_fn_t fn,
                                                                     uint32_t iterations,
                                                                     uint32_t low,
                                                                     uint32_t high)
{
    uint32_t old_mstatus = RV_CLEAR_CSR(mstatus, MSTATUS_MIE);
    HBPROBE_SWD_STAGE_SET();
    const uint32_t start = esp_cpu_get_cycle_count();
    fn(iterations, low, high);
    const uint32_t cycles = esp_cpu_get_cycle_count() - start;
    HBPROBE_SWD_STAGE_CLR();
    RV_SET_CSR(mstatus, old_mstatus & MSTATUS_MIE);
    return cycles;
}

static uint32_t IRAM_ATTR NOINLINE_ATTR hbprobe_dedic_verify_hot_iram(uint32_t raw_mode,
                                                                      uint32_t iterations,
                                                                      uint32_t unroll,
                                                                      uint32_t edge_mask,
                                                                      uint32_t base_high,
                                                                      uint32_t *checksum)
{
    *checksum = 0U;
    uint32_t old_mstatus = RV_CLEAR_CSR(mstatus, MSTATUS_MIE);
    HBPROBE_SWD_STAGE_SET();
    uint32_t cycles = 0U;
    switch (raw_mode) {
    case HBPROBE_DEDIC_VERIFY_MODE_NOP:
        cycles = hbprobe_dedic_verify_loop_nop64(iterations);
        break;
    case HBPROBE_DEDIC_VERIFY_MODE_CSR_SET:
        cycles = hbprobe_dedic_verify_loop_csr_set64_1(iterations);
        break;
    case HBPROBE_DEDIC_VERIFY_MODE_CSR_CLEAR:
        cycles = hbprobe_dedic_verify_loop_csr_clear64_1(iterations);
        break;
    case HBPROBE_DEDIC_VERIFY_MODE_CSR_ALT:
        if (edge_mask == 0x3U) {
            cycles = hbprobe_dedic_verify_loop_csr_alt64_3(iterations);
        } else if (edge_mask == 0xFU) {
            cycles = hbprobe_dedic_verify_loop_csr_alt64_15(iterations);
        } else {
            switch (unroll) {
            case 1:
                cycles = hbprobe_dedic_verify_loop_csr_alt1_1(iterations);
                break;
            case 2:
                cycles = hbprobe_dedic_verify_loop_csr_alt2_1(iterations);
                break;
            case 4:
                cycles = hbprobe_dedic_verify_loop_csr_alt4_1(iterations);
                break;
            case 8:
                cycles = hbprobe_dedic_verify_loop_csr_alt8_1(iterations);
                break;
            case 16:
                cycles = hbprobe_dedic_verify_loop_csr_alt16_1(iterations);
                break;
            case 32:
                cycles = hbprobe_dedic_verify_loop_csr_alt32_1(iterations);
                break;
            case 128:
                cycles = hbprobe_dedic_verify_loop_csr_alt128_1(iterations);
                break;
            case 64:
            default:
                cycles = hbprobe_dedic_verify_loop_csr_alt64_1(iterations);
                break;
            }
        }
        break;
    case HBPROBE_DEDIC_VERIFY_MODE_CSR_REG_ALT:
        cycles = hbprobe_dedic_verify_loop_csr_reg_alt64(iterations, edge_mask);
        break;
    case HBPROBE_DEDIC_VERIFY_MODE_CSRW_ALT:
        cycles = hbprobe_dedic_verify_loop_csrw_alt64(iterations, edge_mask, base_high);
        break;
    case HBPROBE_DEDIC_VERIFY_MODE_WRITE_MASK_ALT:
        cycles = hbprobe_dedic_verify_loop_write_mask_alt64(iterations, edge_mask);
        break;
    default:
        *checksum = 0xBAD00000U | raw_mode;
        break;
    }
    HBPROBE_SWD_STAGE_CLR();
    RV_SET_CSR(mstatus, old_mstatus & MSTATUS_MIE);
    return cycles;
}

static uint32_t SPM_IRAM_ATTR NOINLINE_ATTR hbprobe_dedic_verify_hot_spm(uint32_t raw_mode,
                                                                         uint32_t iterations,
                                                                         uint32_t unroll,
                                                                         uint32_t edge_mask,
                                                                         uint32_t base_high,
                                                                         uint32_t *checksum)
{
    *checksum = 0U;
    uint32_t old_mstatus = RV_CLEAR_CSR(mstatus, MSTATUS_MIE);
    HBPROBE_SWD_STAGE_SET();
    uint32_t cycles = 0U;
    switch (raw_mode) {
    case HBPROBE_DEDIC_VERIFY_MODE_NOP:
        cycles = hbprobe_dedic_verify_loop_spm_nop64(iterations);
        break;
    case HBPROBE_DEDIC_VERIFY_MODE_CSR_SET:
        cycles = hbprobe_dedic_verify_loop_spm_csr_set64_1(iterations);
        break;
    case HBPROBE_DEDIC_VERIFY_MODE_CSR_CLEAR:
        cycles = hbprobe_dedic_verify_loop_spm_csr_clear64_1(iterations);
        break;
    case HBPROBE_DEDIC_VERIFY_MODE_CSR_ALT:
        if (edge_mask == 0x3U) {
            cycles = hbprobe_dedic_verify_loop_spm_csr_alt64_3(iterations);
        } else if (edge_mask == 0xFU) {
            cycles = hbprobe_dedic_verify_loop_spm_csr_alt64_15(iterations);
        } else {
            switch (unroll) {
            case 1:
                cycles = hbprobe_dedic_verify_loop_spm_csr_alt1_1(iterations);
                break;
            case 2:
                cycles = hbprobe_dedic_verify_loop_spm_csr_alt2_1(iterations);
                break;
            case 4:
                cycles = hbprobe_dedic_verify_loop_spm_csr_alt4_1(iterations);
                break;
            case 8:
                cycles = hbprobe_dedic_verify_loop_spm_csr_alt8_1(iterations);
                break;
            case 16:
                cycles = hbprobe_dedic_verify_loop_spm_csr_alt16_1(iterations);
                break;
            case 32:
                cycles = hbprobe_dedic_verify_loop_spm_csr_alt32_1(iterations);
                break;
            case 128:
                cycles = hbprobe_dedic_verify_loop_spm_csr_alt128_1(iterations);
                break;
            case 64:
            default:
                cycles = hbprobe_dedic_verify_loop_spm_csr_alt64_1(iterations);
                break;
            }
        }
        break;
    case HBPROBE_DEDIC_VERIFY_MODE_CSR_REG_ALT:
        cycles = hbprobe_dedic_verify_loop_spm_csr_reg_alt64(iterations, edge_mask);
        break;
    case HBPROBE_DEDIC_VERIFY_MODE_CSRW_ALT:
        cycles = hbprobe_dedic_verify_loop_spm_csrw_alt64(iterations, edge_mask, base_high);
        break;
    case HBPROBE_DEDIC_VERIFY_MODE_WRITE_MASK_ALT:
        cycles = hbprobe_dedic_verify_loop_spm_write_mask_alt64(iterations, edge_mask);
        break;
    default:
        *checksum = 0xBAD00000U | raw_mode;
        break;
    }
    HBPROBE_SWD_STAGE_CLR();
    RV_SET_CSR(mstatus, old_mstatus & MSTATUS_MIE);
    return cycles;
}

static void hbprobe_dedic_verify_finalize(hbprobe_dedic_io_bench_info_t *info,
                                          uint32_t total_ops,
                                          uint32_t total_periods)
{
    if (info->cycles != 0U && info->cpu_hz != 0U) {
        if (total_periods != 0U) {
            info->bits = total_periods;
            info->cycles_per_bit_x1000 = (uint32_t)(((uint64_t)info->cycles * 1000ULL) /
                                                    total_periods);
            info->swclk_khz = (uint32_t)(((uint64_t)info->cpu_hz * total_periods) /
                                         ((uint64_t)info->cycles * 1000ULL));
        } else if (total_ops != 0U) {
            info->bits = total_ops;
            info->cycles_per_bit_x1000 = (uint32_t)(((uint64_t)info->cycles * 1000ULL) /
                                                    total_ops);
            info->swclk_khz = 0U;
        }
    }
}

static void hbprobe_dedic_io_bench_run_verify(uint32_t encoded_mode, uint32_t iterations,
                                              hbprobe_dedic_io_bench_info_t *info)
{
    const uint32_t raw_mode = encoded_mode & 0xFFU;
    const bool use_gpio48 = (encoded_mode & HBPROBE_DEDIC_VERIFY_OPT_GPIO48) != 0U;
    const bool use_spm = (encoded_mode & HBPROBE_DEDIC_VERIFY_OPT_SPM) != 0U;
    uint32_t unroll = hbprobe_dedic_verify_unroll_from_mode(encoded_mode);
    const uint32_t edge_mask = hbprobe_dedic_verify_mask_from_mode(encoded_mode);

    info->version = 2U;
    if (raw_mode == HBPROBE_DEDIC_VERIFY_MODE_NOP ||
        raw_mode == HBPROBE_DEDIC_VERIFY_MODE_CSR_SET ||
        raw_mode == HBPROBE_DEDIC_VERIFY_MODE_CSR_CLEAR ||
        raw_mode == HBPROBE_DEDIC_VERIFY_MODE_CSR_REG_ALT ||
        raw_mode == HBPROBE_DEDIC_VERIFY_MODE_CSRW_ALT ||
        raw_mode == HBPROBE_DEDIC_VERIFY_MODE_WRITE_MASK_ALT ||
        edge_mask != 0x1U) {
        unroll = 64U;
    }

    if ((encoded_mode & HBPROBE_DEDIC_VERIFY_OPT_FLASH) != 0U) {
        info->status |= HBPROBE_DEDIC_BENCH_STATUS_BAD_MODE;
        info->checksum = 0xF1A50000U | raw_mode;
        return;
    }
    uint32_t ops_per_iter = 0U;
    uint32_t periods_per_iter = 0U;
    if (raw_mode == HBPROBE_DEDIC_VERIFY_MODE_NOP ||
        raw_mode == HBPROBE_DEDIC_VERIFY_MODE_CSR_SET ||
        raw_mode == HBPROBE_DEDIC_VERIFY_MODE_CSR_CLEAR) {
        ops_per_iter = unroll;
    } else {
        ops_per_iter = unroll;
        periods_per_iter = unroll / 2U;
    }
    const uint32_t total_ops = ops_per_iter * iterations;
    const uint32_t total_periods = periods_per_iter * iterations;

    uint32_t base_high = edge_mask;
    uint32_t checksum = 0U;
    if (use_gpio48) {
        info->bench_gpio = 48U;
        hbprobe_dedicated_io_set_enabled(false);
        hbprobe_dedicated_io_release();

        gpio_reset_pin(GPIO_NUM_48);
        gpio_set_pull_mode(GPIO_NUM_48, GPIO_FLOATING);
        gpio_set_drive_capability(GPIO_NUM_48, GPIO_DRIVE_CAP_3);

        const int gpio_array[] = {
            GPIO_NUM_48,
        };
        const dedic_gpio_bundle_config_t config = {
            .gpio_array = gpio_array,
            .array_size = 1,
            .flags = {
                .in_en = 1,
                .out_en = 1,
            },
        };
        dedic_gpio_bundle_handle_t bundle = NULL;
        esp_err_t init_ret = dedic_gpio_new_bundle(&config, &bundle);
        info->dedicated_init_err = (int32_t)init_ret;
        info->dedicated_core = (int32_t)esp_cpu_get_core_id();
        info->current_core = (uint32_t)esp_cpu_get_core_id();
        if (init_ret != ESP_OK) {
            info->status |= HBPROBE_DEDIC_BENCH_STATUS_INIT_FAIL;
            return;
        }

        uint32_t out_mask = 0;
        uint32_t in_mask = 0;
        ESP_ERROR_CHECK(dedic_gpio_get_out_mask(bundle, &out_mask));
        ESP_ERROR_CHECK(dedic_gpio_get_in_mask(bundle, &in_mask));
        info->dedicated_out_mask = out_mask;
        info->dedicated_in_mask = in_mask;
        hbprobe_dedic_bench_write_all(base_high);
        hbprobe_dedicated_output_enable(edge_mask);
        hbprobe_dedic_verify_fill_gpio_info(info, 48U);

        info->cycles = use_spm ?
                       hbprobe_dedic_verify_hot_spm(raw_mode, iterations, unroll,
                                                    edge_mask, base_high, &checksum) :
                       hbprobe_dedic_verify_hot_iram(raw_mode, iterations, unroll,
                                                     edge_mask, base_high, &checksum);
        hbprobe_dedic_bench_write_all(base_high);
        hbprobe_dedic_verify_fill_gpio_info(info, 48U);
        info->checksum = checksum ^ 0x48480000U ^ raw_mode ^ (use_spm ? 0x00500000U : 0U);
        hbprobe_dedic_verify_finalize(info, total_ops, total_periods);

        esp_err_t del_ret = dedic_gpio_del_bundle(bundle);
        if (del_ret != ESP_OK) {
            info->status |= HBPROBE_DEDIC_BENCH_STATUS_RESTORE_FAIL;
        }
        hbprobe_swd_io_mode_set(HBPROBE_SWD_IO_DEDICATED, DAP_DEFAULT_SWJ_CLOCK / 1000U);
        if (!hbprobe_dedicated_io_enabled()) {
            info->status |= HBPROBE_DEDIC_BENCH_STATUS_RESTORE_FAIL;
        }
        return;
    }

    info->bench_gpio = PIN_SWCLK_GPIO;
    hbprobe_swd_io_mode_set(HBPROBE_SWD_IO_DEDICATED, DAP_DEFAULT_SWJ_CLOCK / 1000U);
    esp_err_t init_ret = hbprobe_dedicated_io_init();
    info->dedicated_init_err = (int32_t)init_ret;
    info->dedicated_out_mask = hbprobe_dedicated_io_out_mask();
    info->dedicated_in_mask = hbprobe_dedicated_io_in_mask();
    info->dedicated_core = hbprobe_dedicated_io_core_id();
    info->current_core = (uint32_t)esp_cpu_get_core_id();
    if (init_ret != ESP_OK) {
        info->status |= HBPROBE_DEDIC_BENCH_STATUS_INIT_FAIL;
        return;
    }
    hbprobe_dedicated_io_set_enabled(true);
    if (!hbprobe_dedicated_io_enabled()) {
        info->status |= HBPROBE_DEDIC_BENCH_STATUS_NOT_ENABLED;
        return;
    }

    base_high = HBPROBE_DEDIC_SWCLK_MASK | HBPROBE_DEDIC_SWDIO_MASK | HBPROBE_DEDIC_NRESET_MASK |
                edge_mask;
    hbprobe_dedicated_output_enable(HBPROBE_DEDIC_SWCLK_MASK |
                                    HBPROBE_DEDIC_SWDIO_MASK |
                                    HBPROBE_DEDIC_NRESET_MASK);
    hbprobe_dedic_bench_write_all(base_high);
    hbprobe_dedic_verify_fill_gpio_info(info, PIN_SWCLK_GPIO);

    if (raw_mode < HBPROBE_DEDIC_VERIFY_MODE_FIRST ||
        raw_mode > HBPROBE_DEDIC_VERIFY_MODE_LAST) {
        info->status |= HBPROBE_DEDIC_BENCH_STATUS_BAD_MODE;
        return;
    }

    info->cycles = use_spm ?
                   hbprobe_dedic_verify_hot_spm(raw_mode, iterations, unroll,
                                                edge_mask, base_high, &checksum) :
                   hbprobe_dedic_verify_hot_iram(raw_mode, iterations, unroll,
                                                 edge_mask, base_high, &checksum);
    hbprobe_dedic_bench_write_all(base_high);
    hbprobe_dedicated_output_enable(HBPROBE_DEDIC_SWCLK_MASK |
                                    HBPROBE_DEDIC_SWDIO_MASK |
                                    HBPROBE_DEDIC_NRESET_MASK);
    hbprobe_dedic_verify_fill_gpio_info(info, PIN_SWCLK_GPIO);
    info->checksum = checksum ^ 0x07070000U ^ raw_mode ^ (use_spm ? 0x00500000U : 0U);
    hbprobe_dedic_verify_finalize(info, total_ops, total_periods);
}

static void NOINLINE_ATTR hbprobe_dedic_io_align_bench_run(uint32_t encoded_mode, uint32_t padding,
                                                           hbprobe_dedic_io_bench_info_t *info)
{
    memset(info, 0, sizeof(*info));
    info->magic = HBPROBE_DEDIC_IO_BENCH_MAGIC;
    info->version = 4U;
    info->mode = (uint16_t)encoded_mode;
    info->iterations = HBPROBE_DEDIC_ALIGN_ITERATIONS;
    info->cpu_hz = hbprobe_clk_freq_hz(SOC_MOD_CLK_CPU);
    info->current_core = (uint32_t)esp_cpu_get_core_id();
    info->bench_gpio = PIN_SWCLK_GPIO;
    if (info->cpu_hz == 0U) {
        info->cpu_hz = CPU_CLOCK;
    }

    const uint32_t raw_mode = encoded_mode & 0xFFU;
    const bool use_gpio48 = (encoded_mode & HBPROBE_DEDIC_VERIFY_OPT_GPIO48) != 0U;
    const uint32_t edge_mask = hbprobe_dedic_verify_mask_from_mode(encoded_mode);
    if ((encoded_mode & HBPROBE_DEDIC_VERIFY_OPT_FLASH) != 0U) {
        info->status |= HBPROBE_DEDIC_BENCH_STATUS_BAD_MODE;
        info->checksum = 0xA11F0000U | raw_mode;
        return;
    }
    uintptr_t first_csr_addr = 0U;
    esp_err_t gen_ret = hbprobe_dedic_align_generate_code(raw_mode, edge_mask, padding, &first_csr_addr);
    if (gen_ret != ESP_OK) {
        info->status |= HBPROBE_DEDIC_BENCH_STATUS_BAD_MODE;
        info->dedicated_init_err = (int32_t)gen_ret;
        info->checksum = 0xA11E0000U | ((padding & 0xFFU) << 8) | raw_mode;
        return;
    }

    if (use_gpio48) {
        info->bench_gpio = 48U;
        hbprobe_dedicated_io_set_enabled(false);
        hbprobe_dedicated_io_release();

        gpio_reset_pin(GPIO_NUM_48);
        gpio_set_pull_mode(GPIO_NUM_48, GPIO_FLOATING);
        gpio_set_drive_capability(GPIO_NUM_48, GPIO_DRIVE_CAP_3);

        const int gpio_array[] = {
            GPIO_NUM_48,
        };
        const dedic_gpio_bundle_config_t config = {
            .gpio_array = gpio_array,
            .array_size = 1,
            .flags = {
                .in_en = 1,
                .out_en = 1,
            },
        };
        dedic_gpio_bundle_handle_t bundle = NULL;
        esp_err_t init_ret = dedic_gpio_new_bundle(&config, &bundle);
        info->dedicated_init_err = (int32_t)init_ret;
        info->dedicated_core = (int32_t)esp_cpu_get_core_id();
        if (init_ret != ESP_OK) {
            info->status |= HBPROBE_DEDIC_BENCH_STATUS_INIT_FAIL;
            return;
        }

        uint32_t out_mask = 0U;
        uint32_t in_mask = 0U;
        ESP_ERROR_CHECK(dedic_gpio_get_out_mask(bundle, &out_mask));
        ESP_ERROR_CHECK(dedic_gpio_get_in_mask(bundle, &in_mask));
        info->dedicated_out_mask = out_mask;
        info->dedicated_in_mask = in_mask;

        const uint32_t base_high = edge_mask;
        const uint32_t low = base_high & ~edge_mask;
        const uint32_t high = base_high | edge_mask;
        hbprobe_dedic_bench_write_all(base_high);
        hbprobe_dedicated_output_enable(edge_mask);
        hbprobe_dedic_verify_fill_gpio_info(info, 48U);

        info->cycles = hbprobe_dedic_align_hot_iram((hbprobe_dedic_align_exec_fn_t)s_hbprobe_dedic_align_code,
                                                    HBPROBE_DEDIC_ALIGN_ITERATIONS, low, high);
        hbprobe_dedic_bench_write_all(base_high);
        hbprobe_dedic_verify_fill_gpio_info(info, 48U);

        const uint32_t total_ops = 64U * HBPROBE_DEDIC_ALIGN_ITERATIONS;
        const uint32_t total_periods = (raw_mode == HBPROBE_DEDIC_VERIFY_MODE_CSR_SET ||
                                        raw_mode == HBPROBE_DEDIC_VERIFY_MODE_CSR_CLEAR) ?
                                       0U : (32U * HBPROBE_DEDIC_ALIGN_ITERATIONS);
        info->checksum = (uint32_t)first_csr_addr;
        hbprobe_dedic_verify_finalize(info, total_ops, total_periods);

        esp_err_t del_ret = dedic_gpio_del_bundle(bundle);
        if (del_ret != ESP_OK) {
            info->status |= HBPROBE_DEDIC_BENCH_STATUS_RESTORE_FAIL;
        }
        hbprobe_swd_io_mode_set(HBPROBE_SWD_IO_DEDICATED, DAP_DEFAULT_SWJ_CLOCK / 1000U);
        if (!hbprobe_dedicated_io_enabled()) {
            info->status |= HBPROBE_DEDIC_BENCH_STATUS_RESTORE_FAIL;
        }
        return;
    }

    hbprobe_swd_io_mode_set(HBPROBE_SWD_IO_DEDICATED, DAP_DEFAULT_SWJ_CLOCK / 1000U);
    esp_err_t init_ret = hbprobe_dedicated_io_init();
    info->dedicated_init_err = (int32_t)init_ret;
    info->dedicated_out_mask = hbprobe_dedicated_io_out_mask();
    info->dedicated_in_mask = hbprobe_dedicated_io_in_mask();
    info->dedicated_core = hbprobe_dedicated_io_core_id();
    if (init_ret != ESP_OK) {
        info->status |= HBPROBE_DEDIC_BENCH_STATUS_INIT_FAIL;
        return;
    }
    hbprobe_dedicated_io_set_enabled(true);
    if (!hbprobe_dedicated_io_enabled()) {
        info->status |= HBPROBE_DEDIC_BENCH_STATUS_NOT_ENABLED;
        return;
    }

    const uint32_t base_high = HBPROBE_DEDIC_SWCLK_MASK | HBPROBE_DEDIC_SWDIO_MASK |
                               HBPROBE_DEDIC_NRESET_MASK | edge_mask;
    const uint32_t low = base_high & ~edge_mask;
    const uint32_t high = base_high | edge_mask;
    hbprobe_dedicated_output_enable(HBPROBE_DEDIC_SWCLK_MASK |
                                    HBPROBE_DEDIC_SWDIO_MASK |
                                    HBPROBE_DEDIC_NRESET_MASK);
    hbprobe_dedic_bench_write_all(base_high);
    hbprobe_dedic_verify_fill_gpio_info(info, PIN_SWCLK_GPIO);

    info->cycles = hbprobe_dedic_align_hot_iram((hbprobe_dedic_align_exec_fn_t)s_hbprobe_dedic_align_code,
                                                HBPROBE_DEDIC_ALIGN_ITERATIONS, low, high);
    hbprobe_dedic_bench_write_all(base_high);
    hbprobe_dedicated_output_enable(HBPROBE_DEDIC_SWCLK_MASK |
                                    HBPROBE_DEDIC_SWDIO_MASK |
                                    HBPROBE_DEDIC_NRESET_MASK);
    hbprobe_dedic_verify_fill_gpio_info(info, PIN_SWCLK_GPIO);

    const uint32_t total_ops = 64U * HBPROBE_DEDIC_ALIGN_ITERATIONS;
    const uint32_t total_periods = (raw_mode == HBPROBE_DEDIC_VERIFY_MODE_CSR_SET ||
                                    raw_mode == HBPROBE_DEDIC_VERIFY_MODE_CSR_CLEAR) ?
                                   0U : (32U * HBPROBE_DEDIC_ALIGN_ITERATIONS);
    info->checksum = (uint32_t)first_csr_addr;
    hbprobe_dedic_verify_finalize(info, total_ops, total_periods);
}

static void NOINLINE_ATTR hbprobe_dedic_io_bench_run_gpio48(uint32_t iterations,
                                                            hbprobe_dedic_io_bench_info_t *info)
{
    info->bench_gpio = 48U;
    hbprobe_dedicated_io_set_enabled(false);
    hbprobe_dedicated_io_release();

    gpio_reset_pin(GPIO_NUM_48);
    gpio_set_pull_mode(GPIO_NUM_48, GPIO_FLOATING);
    gpio_set_drive_capability(GPIO_NUM_48, GPIO_DRIVE_CAP_3);

    const int gpio_array[] = {
        GPIO_NUM_48,
    };
    const dedic_gpio_bundle_config_t config = {
        .gpio_array = gpio_array,
        .array_size = 1,
        .flags = {
            .in_en = 1,
            .out_en = 1,
        },
    };
    dedic_gpio_bundle_handle_t bundle = NULL;
    esp_err_t init_ret = dedic_gpio_new_bundle(&config, &bundle);
    info->dedicated_init_err = (int32_t)init_ret;
    info->dedicated_core = (int32_t)esp_cpu_get_core_id();
    info->current_core = (uint32_t)esp_cpu_get_core_id();
    if (init_ret != ESP_OK) {
        info->status |= HBPROBE_DEDIC_BENCH_STATUS_INIT_FAIL;
        return;
    }

    uint32_t out_mask = 0;
    uint32_t in_mask = 0;
    ESP_ERROR_CHECK(dedic_gpio_get_out_mask(bundle, &out_mask));
    ESP_ERROR_CHECK(dedic_gpio_get_in_mask(bundle, &in_mask));
    info->dedicated_out_mask = out_mask;
    info->dedicated_in_mask = in_mask;
    info->swclk_out_sel = GPIO.func_out_sel_cfg[GPIO_NUM_48].out_sel;
    info->swdio_out_sel = 0U;
    info->swclk_output_enabled = (GPIO.enable1.val & BIT(GPIO_NUM_48 - 32)) ? 1U : 0U;
    info->swdio_output_enabled = 0U;

    uint32_t old_mstatus = RV_CLEAR_CSR(mstatus, MSTATUS_MIE);
    HBPROBE_SWD_MARKER_SET();
    hbprobe_dedic_bench_swclk_seti();
    uint32_t start = esp_cpu_get_cycle_count();
    for (uint32_t i = 0; i < iterations; i++) {
        HBPROBE_DEDIC_BENCH_REPEAT_32(HBPROBE_DEDIC_BENCH_TOGGLE_SETCLR_STEP());
    }
    uint32_t end = esp_cpu_get_cycle_count();
    HBPROBE_SWD_MARKER_CLR();
    RV_SET_CSR(mstatus, old_mstatus & MSTATUS_MIE);

    hbprobe_dedic_bench_swclk_seti();
    info->cycles = end - start;
    info->checksum = 1U;
    if (info->bits != 0U && info->cycles != 0U && info->cpu_hz != 0U) {
        info->cycles_per_bit_x1000 = (uint32_t)(((uint64_t)info->cycles * 1000ULL) / info->bits);
        info->swclk_khz = (uint32_t)(((uint64_t)info->cpu_hz * info->bits) /
                                     ((uint64_t)info->cycles * 1000ULL));
    }

    esp_err_t del_ret = dedic_gpio_del_bundle(bundle);
    if (del_ret != ESP_OK) {
        info->status |= HBPROBE_DEDIC_BENCH_STATUS_RESTORE_FAIL;
    }
    hbprobe_swd_io_mode_set(HBPROBE_SWD_IO_DEDICATED, DAP_DEFAULT_SWJ_CLOCK / 1000U);
    if (!hbprobe_dedicated_io_enabled()) {
        info->status |= HBPROBE_DEDIC_BENCH_STATUS_RESTORE_FAIL;
    }
}

static void NOINLINE_ATTR hbprobe_dedic_io_bench_run(uint32_t mode, uint32_t iterations,
                                                     hbprobe_dedic_io_bench_info_t *info)
{
    memset(info, 0, sizeof(*info));
    info->magic = HBPROBE_DEDIC_IO_BENCH_MAGIC;
    info->version = 1U;
    info->mode = (uint16_t)mode;
    if (iterations == 0U) {
        iterations = HBPROBE_DEDIC_BENCH_DEFAULT_ITERATIONS;
    }
    if (iterations > HBPROBE_DEDIC_BENCH_MAX_ITERATIONS) {
        iterations = HBPROBE_DEDIC_BENCH_MAX_ITERATIONS;
    }
    info->iterations = iterations;
    info->bits = iterations * 32U;
    info->cpu_hz = hbprobe_clk_freq_hz(SOC_MOD_CLK_CPU);
    info->current_core = (uint32_t)esp_cpu_get_core_id();
    info->bench_gpio = PIN_SWCLK_GPIO;
    if (info->cpu_hz == 0U) {
        info->cpu_hz = CPU_CLOCK;
    }

    const uint32_t raw_mode = mode & 0xFFU;
    if (raw_mode >= HBPROBE_DEDIC_VERIFY_MODE_FIRST &&
        raw_mode <= HBPROBE_DEDIC_VERIFY_MODE_LAST) {
        hbprobe_dedic_io_bench_run_verify(mode, iterations, info);
        return;
    }

    if (mode == HBPROBE_DEDIC_BENCH_MODE_GPIO48_TOGGLE_SETCLR) {
        hbprobe_dedic_io_bench_run_gpio48(iterations, info);
        return;
    }

    hbprobe_swd_io_mode_set(HBPROBE_SWD_IO_DEDICATED, DAP_DEFAULT_SWJ_CLOCK / 1000U);
    esp_err_t init_ret = hbprobe_dedicated_io_init();
    info->dedicated_init_err = (int32_t)init_ret;
    info->dedicated_out_mask = hbprobe_dedicated_io_out_mask();
    info->dedicated_in_mask = hbprobe_dedicated_io_in_mask();
    info->dedicated_core = hbprobe_dedicated_io_core_id();
    info->swclk_out_sel = GPIO.func_out_sel_cfg[PIN_SWCLK_GPIO].out_sel;
    info->swdio_out_sel = GPIO.func_out_sel_cfg[PIN_SWDIO_GPIO].out_sel;
    info->swclk_output_enabled = (GPIO.enable.val & PIN_SWCLK_MASK) ? 1U : 0U;
    info->swdio_output_enabled = (GPIO.enable.val & PIN_SWDIO_MASK) ? 1U : 0U;
    if (init_ret != ESP_OK) {
        info->status |= HBPROBE_DEDIC_BENCH_STATUS_INIT_FAIL;
        return;
    }
    hbprobe_dedicated_io_set_enabled(true);
    if (!hbprobe_dedicated_io_enabled()) {
        info->status |= HBPROBE_DEDIC_BENCH_STATUS_NOT_ENABLED;
        return;
    }

    const uint32_t base_high = HBPROBE_DEDIC_NRESET_MASK |
                               HBPROBE_DEDIC_SWCLK_MASK |
                               HBPROBE_DEDIC_SWDIO_MASK;
    hbprobe_dedicated_output_enable(HBPROBE_DEDIC_SWCLK_MASK |
                                    HBPROBE_DEDIC_NRESET_MASK);
    if (mode == HBPROBE_DEDIC_BENCH_MODE_READ_SETCLR ||
        mode == HBPROBE_DEDIC_BENCH_MODE_READ_WRITEALL) {
        hbprobe_dedicated_output_disable(HBPROBE_DEDIC_SWDIO_MASK);
    } else {
        hbprobe_dedicated_output_enable(HBPROBE_DEDIC_SWDIO_MASK);
    }
    hbprobe_dedic_bench_write_all(base_high);

    uint32_t checksum = 0U;
    uint32_t pattern = 0xA5A55A5AU ^ iterations ^ esp_cpu_get_cycle_count();
    uint32_t swdio_level = 1U;
    uint32_t old_mstatus = RV_CLEAR_CSR(mstatus, MSTATUS_MIE);
    HBPROBE_SWD_STAGE_SET();
    uint32_t start = esp_cpu_get_cycle_count();
    switch (mode) {
    case HBPROBE_DEDIC_BENCH_MODE_TOGGLE_SETCLR:
        for (uint32_t i = 0; i < iterations; i++) {
            HBPROBE_DEDIC_BENCH_REPEAT_32(HBPROBE_DEDIC_BENCH_TOGGLE_SETCLR_STEP());
        }
        break;
    case HBPROBE_DEDIC_BENCH_MODE_TOGGLE_WRITEALL:
        for (uint32_t i = 0; i < iterations; i++) {
            HBPROBE_DEDIC_BENCH_REPEAT_32(HBPROBE_DEDIC_BENCH_TOGGLE_WRITEALL_STEP(base_high));
        }
        break;
    case HBPROBE_DEDIC_BENCH_MODE_READ_SETCLR:
        for (uint32_t i = 0; i < iterations; i++) {
            HBPROBE_DEDIC_BENCH_REPEAT_32(HBPROBE_DEDIC_BENCH_READ_SETCLR_STEP(checksum));
        }
        break;
    case HBPROBE_DEDIC_BENCH_MODE_READ_WRITEALL:
        for (uint32_t i = 0; i < iterations; i++) {
            HBPROBE_DEDIC_BENCH_REPEAT_32(HBPROBE_DEDIC_BENCH_READ_WRITEALL_STEP(base_high, checksum));
        }
        break;
    case HBPROBE_DEDIC_BENCH_MODE_WRITE_WRITEALL:
        for (uint32_t i = 0; i < iterations; i++) {
            HBPROBE_DEDIC_BENCH_WRITEALL_32(base_high, pattern);
            checksum ^= pattern;
        }
        break;
    case HBPROBE_DEDIC_BENCH_MODE_WRITE_SETCLR_TRACK:
        for (uint32_t i = 0; i < iterations; i++) {
            HBPROBE_DEDIC_BENCH_SETCLR_TRACK_32(pattern, swdio_level);
            checksum ^= pattern;
        }
        break;
    default:
        info->status |= HBPROBE_DEDIC_BENCH_STATUS_BAD_MODE;
        break;
    }
    uint32_t end = esp_cpu_get_cycle_count();
    HBPROBE_SWD_STAGE_CLR();
    RV_SET_CSR(mstatus, old_mstatus & MSTATUS_MIE);

    hbprobe_dedic_bench_write_all(base_high);
    hbprobe_dedicated_output_enable(HBPROBE_DEDIC_SWCLK_MASK |
                                    HBPROBE_DEDIC_SWDIO_MASK |
                                    HBPROBE_DEDIC_NRESET_MASK);
    info->swclk_output_enabled = (GPIO.enable.val & PIN_SWCLK_MASK) ? 1U : 0U;
    info->swdio_output_enabled = (GPIO.enable.val & PIN_SWDIO_MASK) ? 1U : 0U;

    info->cycles = end - start;
    info->checksum = checksum ^ swdio_level;
    if (info->bits != 0U && info->cycles != 0U && info->cpu_hz != 0U) {
        info->cycles_per_bit_x1000 = (uint32_t)(((uint64_t)info->cycles * 1000ULL) / info->bits);
        info->swclk_khz = (uint32_t)(((uint64_t)info->cpu_hz * info->bits) /
                                     ((uint64_t)info->cycles * 1000ULL));
    }
}
#endif

static esp_err_t hbprobe_gpio_pin_test(uint32_t gpio_num, uint32_t mode)
{
    if (gpio_num >= GPIO_NUM_MAX) {
        return ESP_ERR_INVALID_ARG;
    }

    gpio_num_t pin = (gpio_num_t)gpio_num;
    if (mode == 0U) {
        gpio_reset_pin(pin);
        const gpio_config_t input_cfg = {
            .pin_bit_mask = BIT64(pin),
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        return gpio_config(&input_cfg);
    }

    if (mode == 1U || mode == 2U) {
        const gpio_config_t output_cfg = {
            .pin_bit_mask = BIT64(pin),
            .mode = GPIO_MODE_OUTPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        esp_err_t ret = gpio_config(&output_cfg);
        if (ret != ESP_OK) {
            return ret;
        }
        (void)gpio_set_drive_capability(pin, GPIO_DRIVE_CAP_1);
        return gpio_set_level(pin, mode == 2U ? 1 : 0);
    }

    return ESP_ERR_INVALID_ARG;
}

static esp_err_t hbprobe_gpio_pin_read(uint32_t gpio_num, hbprobe_gpio_pin_read_info_t *info)
{
    if (gpio_num >= GPIO_NUM_MAX || info == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    gpio_num_t pin = (gpio_num_t)gpio_num;
    gpio_reset_pin(pin);
    const gpio_config_t input_cfg = {
        .pin_bit_mask = BIT64(pin),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t ret = gpio_config(&input_cfg);
    if (ret != ESP_OK) {
        return ret;
    }

    info->magic = HBPROBE_GPIO_PIN_READ_MAGIC;
    info->gpio = (uint16_t)gpio_num;
    info->level = (uint16_t)(gpio_get_level(pin) ? 1U : 0U);
    return ESP_OK;
}

static void board_power_init(void)
{
    const esp_ldo_channel_config_t ldo4_config = {
        .chan_id = 4,
        .voltage_mv = 3300,
        .flags.adjustable = true,
    };

    ESP_ERROR_CHECK(esp_ldo_acquire_channel(&ldo4_config, &s_ldo_vo4));
    ESP_LOGI(TAG, "ESP_LDO_VO4 configured to 3.3 V for board pad domain");
}

static void board_default_gpio_init(void)
{
#if BOARD_DEFAULT_LOW_GPIO != GPIO_NUM_NC
    gpio_reset_pin(BOARD_DEFAULT_LOW_GPIO);
    gpio_set_level(BOARD_DEFAULT_LOW_GPIO, 0);
    const gpio_config_t default_low_config = {
        .pin_bit_mask = BIT64(BOARD_DEFAULT_LOW_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&default_low_config));
    gpio_set_drive_capability(BOARD_DEFAULT_LOW_GPIO, GPIO_DRIVE_CAP_1);
    gpio_set_level(BOARD_DEFAULT_LOW_GPIO, 0);
#endif
}

static inline void IRAM_ATTR trace_pulse(gpio_num_t gpio_num)
{
#if HBPROBE_TRACE_GPIO_ENABLE
    gpio_set_level(gpio_num, 1);
    gpio_set_level(gpio_num, 0);
#else
    (void)gpio_num;
#endif
}

static inline size_t IRAM_ATTR cache_sync_len(size_t len)
{
    return (len + CACHE_SYNC_LINE_SIZE - 1U) & ~(CACHE_SYNC_LINE_SIZE - 1U);
}

static inline uint32_t hbprobe_raw_u32_le(const uint8_t *data)
{
    return (uint32_t)data[0] |
           ((uint32_t)data[1] << 8) |
           ((uint32_t)data[2] << 16) |
           ((uint32_t)data[3] << 24);
}

static void hbprobe_raw_mem_error(uint32_t mode, uint32_t address, uint32_t words,
                                  uint32_t status, hbprobe_swd_mem_bench_result_t *result)
{
    *result = (hbprobe_swd_mem_bench_result_t) {
        .magic = HBPROBE_SWD_MEM_BENCH_MAGIC,
        .version = HBPROBE_SWD_MEM_BENCH_VERSION,
        .status = status,
        .mode = mode,
        .address = address,
        .words = words,
        .timer_freq_hz = 1000000U,
        .io_mode = (uint32_t)hbprobe_swd_io_mode_get(),
        .dedicated_enabled = hbprobe_dedicated_io_enabled() ? 1U : 0U,
        .fast_clock = DAP_Data.fast_clock,
        .first_mismatch_index = UINT32_MAX,
    };
}

static bool hbprobe_raw_mem_send_response(uint32_t send_len)
{
    (void)esp_cache_msync(s_raw_dap_resp_buf, cache_sync_len(send_len),
                          ESP_CACHE_MSYNC_FLAG_TYPE_DATA |
                          ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    if (!usbd_edpt_claim(0, HBPROBE_BULK_EP_IN)) {
        return false;
    }
    if (!usbd_edpt_xfer(0, HBPROBE_BULK_EP_IN, s_raw_dap_resp_buf, send_len)) {
        usbd_edpt_release(0, HBPROBE_BULK_EP_IN);
        return false;
    }
    s_raw_dap_response_inflight = true;
    return true;
}

#if HBPROBE_ENABLE_DSI_TX
static bool hbprobe_dap_command_safe_while_dsi(uint8_t command)
{
    switch (command) {
    case ID_DAP_Info:
    case ID_DAP_HostStatus:
    case ID_DAP_Disconnect:
    case ID_DAP_Delay:
    case ID_DAP_SWO_Transport:
    case ID_DAP_SWO_Mode:
    case ID_DAP_SWO_Baudrate:
    case ID_DAP_SWO_Control:
    case ID_DAP_SWO_Status:
    case ID_DAP_SWO_ExtendedStatus:
    case ID_DAP_SWO_Data:
    case ID_DAP_UART_Transport:
    case ID_DAP_UART_Configure:
    case ID_DAP_UART_Control:
    case ID_DAP_UART_Status:
    case ID_DAP_UART_Transfer:
        return true;
    default:
        return false;
    }
}

static bool hbprobe_dap_send_dsi_busy(uint8_t command)
{
    s_raw_dap_resp_buf[0] = command;
    s_raw_dap_resp_buf[1] = DAP_ERROR;
    return hbprobe_raw_mem_send_response(2U);
}
#endif

static bool hbprobe_gowin_prog_send_response(const uint8_t *request, uint32_t request_len)
{
    uint32_t response_len = 0;
    if (!hbprobe_gowin_prog_bulk_execute(request, request_len,
                                         s_raw_dap_resp_buf, sizeof(s_raw_dap_resp_buf),
                                         &response_len)) {
        return false;
    }
    return hbprobe_raw_mem_send_response(response_len);
}

static bool hbprobe_raw_mem_block_execute(const uint8_t *request, uint32_t request_len)
{
    hbprobe_swd_mem_bench_result_t result;
    uint32_t mode = request_len >= 2U ? request[1] : UINT32_MAX;
    uint32_t address = request_len >= 8U ? hbprobe_raw_u32_le(&request[4]) : 0U;
    uint32_t words = request_len >= 12U ? hbprobe_raw_u32_le(&request[8]) : 0U;
    uint32_t data_bytes = 0;

    s_raw_dap_resp_buf[0] = ID_DAP_Vendor15;
    if (request_len < 12U) {
        hbprobe_raw_mem_error(mode, address, words,
                              HBPROBE_SWD_MEM_BENCH_STATUS_BAD_COUNT, &result);
    } else if (words == 0U || words > HBPROBE_SWD_MEM_RAW_MAX_WORDS) {
        hbprobe_raw_mem_error(mode, address, words,
                              HBPROBE_SWD_MEM_BENCH_STATUS_BAD_COUNT, &result);
    } else if (mode == HBPROBE_SWD_MEM_BENCH_MODE_WRITE &&
               request_len < (12U + (words * 4U))) {
        hbprobe_raw_mem_error(mode, address, words,
                              HBPROBE_SWD_MEM_BENCH_STATUS_BAD_COUNT, &result);
    } else {
        const uint8_t *write_payload = mode == HBPROBE_SWD_MEM_BENCH_MODE_WRITE ? &request[12] : NULL;
        uint8_t *read_payload = &s_raw_dap_resp_buf[1U + sizeof(result)];
        data_bytes = hbprobe_swd_mem_block_execute(mode, address, words,
                                                   write_payload, read_payload, &result,
                                                   HBPROBE_SWD_MEM_RAW_MAX_WORDS);
    }

    memcpy(&s_raw_dap_resp_buf[1], &result, sizeof(result));
    return hbprobe_raw_mem_send_response(1U + sizeof(result) + data_bytes);
}

#if HBPROBE_PIN_TOGGLE_TEST
static void IRAM_ATTR pin_toggle_test_loop(void)
{
    const gpio_config_t pin_config = {
        .pin_bit_mask = BIT64(PIN_TOGGLE_SWDIO) | BIT64(PIN_TOGGLE_SWCLK) | BIT64(PIN_TOGGLE_SWO) |
                        BIT64(PIN_TOGGLE_MIRROR_SWDIO) | BIT64(PIN_TOGGLE_MIRROR_SWCLK) |
                        BIT64(PIN_TOGGLE_MIRROR_SWO),
        .mode = GPIO_MODE_INPUT_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&pin_config));
    gpio_set_drive_capability(PIN_TOGGLE_SWDIO, GPIO_DRIVE_CAP_3);
    gpio_set_drive_capability(PIN_TOGGLE_SWCLK, GPIO_DRIVE_CAP_3);
    gpio_set_drive_capability(PIN_TOGGLE_SWO, GPIO_DRIVE_CAP_3);
    gpio_set_drive_capability(PIN_TOGGLE_MIRROR_SWDIO, GPIO_DRIVE_CAP_3);
    gpio_set_drive_capability(PIN_TOGGLE_MIRROR_SWCLK, GPIO_DRIVE_CAP_3);
    gpio_set_drive_capability(PIN_TOGGLE_MIRROR_SWO, GPIO_DRIVE_CAP_3);

    while (true) {
        gpio_ll_set_level(&GPIO, PIN_TOGGLE_SWDIO, 1);
        gpio_ll_set_level(&GPIO, PIN_TOGGLE_SWCLK, 0);
        gpio_ll_set_level(&GPIO, PIN_TOGGLE_SWO, 1);
        gpio_ll_set_level(&GPIO, PIN_TOGGLE_MIRROR_SWDIO, 1);
        gpio_ll_set_level(&GPIO, PIN_TOGGLE_MIRROR_SWCLK, 0);
        gpio_ll_set_level(&GPIO, PIN_TOGGLE_MIRROR_SWO, 1);
        esp_rom_delay_us(5);
        gpio_ll_set_level(&GPIO, PIN_TOGGLE_SWDIO, 0);
        gpio_ll_set_level(&GPIO, PIN_TOGGLE_SWCLK, 1);
        gpio_ll_set_level(&GPIO, PIN_TOGGLE_SWO, 0);
        gpio_ll_set_level(&GPIO, PIN_TOGGLE_MIRROR_SWDIO, 0);
        gpio_ll_set_level(&GPIO, PIN_TOGGLE_MIRROR_SWCLK, 1);
        gpio_ll_set_level(&GPIO, PIN_TOGGLE_MIRROR_SWO, 0);
        esp_rom_delay_us(5);
    }
}
#endif

static void fill_tx_pattern(void)
{
    if (s_tx_buf == NULL) {
        return;
    }
    for (size_t i = 0; i < TX_CHUNK; ++i) {
        s_tx_buf[i] = (uint8_t)(i ^ (i >> 8) ^ 0xA5);
    }
    (void)esp_cache_msync(s_tx_buf, cache_sync_len(TX_CHUNK),
                          ESP_CACHE_MSYNC_FLAG_TYPE_DATA |
                          ESP_CACHE_MSYNC_FLAG_DIR_C2M);
}

static bool source_tx_buffer_prepare(void)
{
    if (s_tx_buf != NULL) {
        return true;
    }

    s_tx_buf = heap_caps_aligned_alloc(CACHE_SYNC_LINE_SIZE, TX_CHUNK,
                                       MALLOC_CAP_INTERNAL |
                                       MALLOC_CAP_DMA |
                                       MALLOC_CAP_8BIT);
    if (s_tx_buf == NULL) {
        ESP_LOGE(TAG, "failed to allocate source TX buffer: %u bytes", (unsigned)TX_CHUNK);
        return false;
    }

    fill_tx_pattern();
    return true;
}

static bool cdc_source_mode_active(hbprobe_cdc_mode_t mode)
{
    return mode == HBPROBE_CDC_MODE_SOURCE || mode == HBPROBE_CDC_MODE_BIDIR;
}

static void source_tx_buffer_release_if_unused(void)
{
    if (s_mode == HBPROBE_MODE_SOURCE || cdc_source_mode_active(s_cdc_mode) ||
        s_source_tx_inflight_ep_mask != 0U) {
        return;
    }

    heap_caps_free(s_tx_buf);
    s_tx_buf = NULL;
}

static void reset_stats(void)
{
    memset(&s_stats, 0, sizeof(s_stats));
    s_stats.magic = HBPROBE_STATS_MAGIC;
    s_stats.version = 1;
    s_stats.mode = s_mode;
}

static bool IRAM_ATTR source_submit_ep(uint8_t ep_addr)
{
    if (s_mode != HBPROBE_MODE_SOURCE || s_vendor_open_mask == 0) {
        return false;
    }
    if (s_tx_buf == NULL) {
        return false;
    }
    if ((ep_addr == HBPROBE_LA_EP_IN0 || ep_addr == HBPROBE_LA_EP_IN1) &&
        hbprobe_usb_stream_owner_get() !=
            HBPROBE_USB_STREAM_OWNER_SOURCE) {
        return false;
    }
    const uint32_t ep_bit = BIT(ep_addr & 0x0FU);
    if ((s_source_tx_inflight_ep_mask & ep_bit) != 0U) {
        return false;
    }

    if (!usbd_edpt_claim(0, ep_addr)) {
        trace_pulse(TRACE_GPIO_ERROR);
        return false;
    }

    trace_pulse(TRACE_GPIO_SUBMIT);
    if (!usbd_edpt_xfer(0, ep_addr, s_tx_buf, TX_CHUNK)) {
        usbd_edpt_release(0, ep_addr);
        trace_pulse(TRACE_GPIO_ERROR);
        return false;
    }

    s_source_tx_inflight_ep_mask |= ep_bit;
    s_stats.tx_bytes += TX_CHUNK;
    s_stats.tx_packets++;
    return true;
}

static void IRAM_ATTR source_submit_all(void)
{
    if (s_vendor_open_mask & DAP_OPEN_BIT) {
        source_submit_ep(HBPROBE_BULK_EP_IN);
    }
    if (s_vendor_open_mask & BRIDGE_OPEN_BIT) {
        source_submit_ep(HBPROBE_BRIDGE_EP_IN);
        source_submit_ep(HBPROBE_BRIDGE_EP_IN1);
    }
    if (s_vendor_open_mask & LA_OPEN_BIT) {
        source_submit_ep(HBPROBE_LA_EP_IN0);
        source_submit_ep(HBPROBE_LA_EP_IN1);
    }
}

static uint8_t *IRAM_ATTR sink_buf_for_ep(uint8_t ep_addr)
{
    if (ep_addr == HBPROBE_BRIDGE_EP_OUT) {
        return s_rx_bridge_buf;
    }
    if (ep_addr == HBPROBE_BRIDGE_EP_OUT1) {
        return s_rx_bridge1_buf;
    }
    if (ep_addr == HBPROBE_LA_EP_OUT) {
        return s_rx_la_buf;
    }
    return s_rx_dap_buf;
}

static uint32_t IRAM_ATTR sink_buf_size_for_ep(uint8_t ep_addr)
{
    if (ep_addr == HBPROBE_BRIDGE_EP_OUT ||
        ep_addr == HBPROBE_BRIDGE_EP_OUT1) {
        return BRIDGE_RX_CHUNK;
    }
    if (ep_addr == HBPROBE_LA_EP_OUT) {
        return LA_RX_CHUNK;
    }
    return DAP_RX_CHUNK;
}

static bool IRAM_ATTR sink_submit_out_ep(uint8_t ep_addr)
{
    if (s_vendor_open_mask == 0) {
        return false;
    }
    if (!usbd_edpt_claim(0, ep_addr)) {
        return false;
    }
    if (!usbd_edpt_xfer(0, ep_addr, sink_buf_for_ep(ep_addr),
                        sink_buf_size_for_ep(ep_addr))) {
        usbd_edpt_release(0, ep_addr);
        return false;
    }
    return true;
}

static void target_uart_init(void)
{
    const uart_config_t uart_config = {
        .baud_rate = TARGET_UART_DEFAULT_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    ESP_ERROR_CHECK(uart_driver_install(TARGET_UART, 64 * 1024, 16 * 1024, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(TARGET_UART, &uart_config));
    ESP_ERROR_CHECK(uart_set_pin(TARGET_UART, TARGET_UART_TX_GPIO, TARGET_UART_RX_GPIO,
                                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
}

static void IRAM_ATTR sink_submit_all_out(void)
{
    if (s_vendor_open_mask & DAP_OPEN_BIT) {
        sink_submit_out_ep(HBPROBE_BULK_EP_OUT);
    }
    if (s_vendor_open_mask & BRIDGE_OPEN_BIT) {
        sink_submit_out_ep(HBPROBE_BRIDGE_EP_OUT);
        sink_submit_out_ep(HBPROBE_BRIDGE_EP_OUT1);
    }
    if (s_vendor_open_mask & LA_OPEN_BIT) {
        sink_submit_out_ep(HBPROBE_LA_EP_OUT);
    }
}

static bool dap_send_next_response(void)
{
    uint8_t *send_buf = NULL;
    size_t send_len = 0;

    if (!DAP_queue_peek_send_buf(&s_dap_cmd_queue, &send_buf, &send_len)) {
        s_dap_response_idle = true;
        return false;
    }

    if (send_len == 0 || !usbd_edpt_claim(0, HBPROBE_BULK_EP_IN)) {
        s_dap_response_idle = true;
        return false;
    }

    esp_err_t tx_sync = esp_cache_msync(send_buf, cache_sync_len(send_len),
                                        ESP_CACHE_MSYNC_FLAG_TYPE_DATA |
                                        ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    if (tx_sync != ESP_OK) {
        trace_pulse(TRACE_GPIO_ERROR);
    }

    s_dap_response_idle = false;
    if (!usbd_edpt_xfer(0, HBPROBE_BULK_EP_IN, send_buf, send_len)) {
        usbd_edpt_release(0, HBPROBE_BULK_EP_IN);
        s_dap_response_idle = true;
        return false;
    }

    DAP_queue_pop_send_buf(&s_dap_cmd_queue);
    return true;
}

static void device_event_handler(tinyusb_event_t *event, void *arg)
{
    (void)arg;
    switch (event->id) {
    case TINYUSB_EVENT_ATTACHED:
        ESP_LOGI(TAG, "USB attached on rhport %u", event->rhport);
        break;
    case TINYUSB_EVENT_DETACHED:
        ESP_LOGI(TAG, "USB detached on rhport %u", event->rhport);
#if HBPROBE_ENABLE_UVC_H264
        hbprobe_uvc_h264_usb_event(HBPROBE_UVC_USB_DETACHED);
#endif
#if HBPROBE_ENABLE_DSI_TX
        hbprobe_dsi_tx_request_stop();
#endif
        break;
#ifdef CONFIG_TINYUSB_SUSPEND_CALLBACK
    case TINYUSB_EVENT_SUSPENDED:
        ESP_LOGI(TAG, "USB suspended on rhport %u", event->rhport);
#if HBPROBE_ENABLE_UVC_H264
        hbprobe_uvc_h264_usb_event(HBPROBE_UVC_USB_SUSPENDED);
#endif
        break;
#endif
#ifdef CONFIG_TINYUSB_RESUME_CALLBACK
    case TINYUSB_EVENT_RESUMED:
        ESP_LOGI(TAG, "USB resumed on rhport %u", event->rhport);
#if HBPROBE_ENABLE_UVC_H264
        hbprobe_uvc_h264_usb_event(HBPROBE_UVC_USB_RESUMED);
#endif
        break;
#endif
    default:
        break;
    }
}

static void set_mode(hbprobe_mode_t mode)
{
    if (mode > HBPROBE_MODE_ECHO) {
        mode = HBPROBE_MODE_IDLE;
    }
    if (mode == HBPROBE_MODE_SOURCE) {
        if (!hbprobe_usb_stream_owner_try_acquire(
                HBPROBE_USB_STREAM_OWNER_SOURCE) ||
            !source_tx_buffer_prepare()) {
            hbprobe_usb_stream_owner_release(
                HBPROBE_USB_STREAM_OWNER_SOURCE);
            mode = HBPROBE_MODE_IDLE;
        }
    }
    s_mode = mode;
    s_stats.mode = mode;
    if (mode == HBPROBE_MODE_SOURCE) {
        source_submit_all();
    } else if (mode == HBPROBE_MODE_SINK || mode == HBPROBE_MODE_ECHO) {
        sink_submit_all_out();
    } else {
        const uint32_t la_ep_mask = BIT(HBPROBE_LA_EP_IN0 & 0x0fU) |
                                    BIT(HBPROBE_LA_EP_IN1 & 0x0fU);
        if ((s_source_tx_inflight_ep_mask & la_ep_mask) == 0U) {
            hbprobe_usb_stream_owner_release(
                HBPROBE_USB_STREAM_OWNER_SOURCE);
        }
        source_tx_buffer_release_if_unused();
    }
}

static inline uint32_t hbprobe_dwc2_reg_read(uintptr_t base, uint32_t offset)
{
    return *(volatile const uint32_t *)(base + offset);
}

static void hbprobe_usb_dwc2_get_status(uint8_t rhport,
                                        hbprobe_usb_dwc2_status_t *status)
{
    memset(status, 0, sizeof(*status));
    status->magic = HBPROBE_USB_DWC2_STATUS_MAGIC;
    status->version = 1;
    status->rhport = rhport;
    status->speed = tud_speed_get();
    uintptr_t base = (rhport == TINYUSB_PORT_HIGH_SPEED_0) ?
        HBPROBE_DWC2_HS_REG_BASE : HBPROBE_DWC2_FS_REG_BASE;
    status->base_addr = (uint32_t)base;

    status->gahbcfg = hbprobe_dwc2_reg_read(base, 0x008);
    status->gusbcfg = hbprobe_dwc2_reg_read(base, 0x00C);
    status->gintsts = hbprobe_dwc2_reg_read(base, 0x014);
    status->gintmsk = hbprobe_dwc2_reg_read(base, 0x018);
    status->grxfsiz = hbprobe_dwc2_reg_read(base, 0x024);
    status->dieptxf0 = hbprobe_dwc2_reg_read(base, 0x028);
    status->gsnpsid = hbprobe_dwc2_reg_read(base, 0x040);
    status->ghwcfg2 = hbprobe_dwc2_reg_read(base, 0x048);
    status->ghwcfg3 = hbprobe_dwc2_reg_read(base, 0x04C);
    status->ghwcfg4 = hbprobe_dwc2_reg_read(base, 0x050);
    status->gdfifocfg = hbprobe_dwc2_reg_read(base, 0x05C);
    for (uint32_t i = 0; i < 8U; i++) {
        status->dieptxf[i] = hbprobe_dwc2_reg_read(base, 0x104U + i * 4U);
    }
    status->dsts = hbprobe_dwc2_reg_read(base, 0x808);
    status->diepmsk = hbprobe_dwc2_reg_read(base, 0x810);
    status->daint = hbprobe_dwc2_reg_read(base, 0x818);
    status->daintmsk = hbprobe_dwc2_reg_read(base, 0x81C);
    status->diepempmsk = hbprobe_dwc2_reg_read(base, 0x834);

    uintptr_t ep5 = base + 0x900U + 5U * 0x20U;
    status->ep5_ctl = hbprobe_dwc2_reg_read(ep5, 0x00);
    status->ep5_int = hbprobe_dwc2_reg_read(ep5, 0x08);
    status->ep5_tsiz = hbprobe_dwc2_reg_read(ep5, 0x10);
    status->ep5_dma = hbprobe_dwc2_reg_read(ep5, 0x14);
    status->ep5_dtxfsts = hbprobe_dwc2_reg_read(ep5, 0x18);

    uintptr_t ep6 = base + 0x900U + 6U * 0x20U;
    status->ep6_ctl = hbprobe_dwc2_reg_read(ep6, 0x00);
    status->ep6_int = hbprobe_dwc2_reg_read(ep6, 0x08);
    status->ep6_tsiz = hbprobe_dwc2_reg_read(ep6, 0x10);
    status->ep6_dma = hbprobe_dwc2_reg_read(ep6, 0x14);
    status->ep6_dtxfsts = hbprobe_dwc2_reg_read(ep6, 0x18);
}

bool tud_vendor_control_xfer_cb(uint8_t rhport, uint8_t stage,
                                tusb_control_request_t const *request)
{
    if (request->bmRequestType_bit.type != TUSB_REQ_TYPE_VENDOR) {
        return true;
    }

    switch (request->bRequest) {
    case HBPROBE_REQ_FPGA_SPI_CONFIG:
    case HBPROBE_REQ_FPGA_SPI_XFER:
    case HBPROBE_REQ_FPGA_SPI_GPIO_TEST:
    case HBPROBE_REQ_FPGA_SPI_GPIO_SET:
    case HBPROBE_REQ_FPGA_SPI_RELEASE:
#if HBPROBE_ENABLE_DSI_TX
        if (hbprobe_dsi_tx_blocks_fpga_spi_control()) {
            return false;
        }
#endif
        return hbprobe_fpga_spi_control_xfer_cb(rhport, stage, request);
    case HBPROBE_REQ_FPGA_SPI_STATUS:
    case HBPROBE_REQ_FPGA_SPI_RESULT:
        return hbprobe_fpga_spi_control_xfer_cb(rhport, stage, request);
#if HBPROBE_ENABLE_CSI_RX_SMOKE
    case HBPROBE_REQ_CSI_RX_SMOKE_CONFIG:
    case HBPROBE_REQ_CSI_RX_SMOKE_START:
    case HBPROBE_REQ_CSI_RX_SMOKE_STOP:
    case HBPROBE_REQ_CSI_RX_SMOKE_STATUS:
    case HBPROBE_REQ_CSI_RX_SMOKE_PHY_DEBUG:
    case HBPROBE_REQ_CSI_RX_EXT_CONFIG:
    case HBPROBE_REQ_CSI_RX_STRESS_START:
    case HBPROBE_REQ_CSI_RX_STRESS_STATUS:
    case HBPROBE_REQ_CSI_RX_STRESS_DISCARD_CLEAR:
        return hbprobe_csi_rx_smoke_control_xfer_cb(rhport, stage, request);
#endif
#if HBPROBE_ENABLE_CSI_CAPTURE
    case HBPROBE_REQ_CSI_CAPTURE_CONFIG:
    case HBPROBE_REQ_CSI_CAPTURE_START:
    case HBPROBE_REQ_CSI_CAPTURE_STOP:
    case HBPROBE_REQ_CSI_CAPTURE_STATUS:
    case HBPROBE_REQ_CSI_CAPTURE_MANIFEST:
    case HBPROBE_REQ_CSI_CAPTURE_EXPORT:
        return hbprobe_csi_capture_usb_control_xfer_cb(rhport, stage, request);
#endif
#if HBPROBE_ENABLE_DSI_TX
    case HBPROBE_REQ_DSI_TX_CONFIG:
    case HBPROBE_REQ_DSI_TX_START:
    case HBPROBE_REQ_DSI_TX_STOP:
    case HBPROBE_REQ_DSI_TX_STATUS:
    case HBPROBE_REQ_DSI_TX_STATS_CLEAR:
    case HBPROBE_REQ_DSI_TX_STATS_SNAPSHOT:
        return hbprobe_dsi_tx_control_xfer_cb(rhport, stage, request);
#endif
    default:
        break;
    }

    if (stage != CONTROL_STAGE_SETUP) {
        return true;
    }

    switch (request->bRequest) {
    case HBPROBE_REQ_SET_MODE:
        set_mode((hbprobe_mode_t)request->wValue);
        return tud_control_status(rhport, request);

    case HBPROBE_REQ_RESET:
        reset_stats();
        return tud_control_status(rhport, request);

    case HBPROBE_REQ_GET_STATS:
        s_stats.mode = s_mode;
        s_stats.usb_speed = tud_speed_get();
        return tud_control_xfer(rhport, request, &s_stats, sizeof(s_stats));

    case HBPROBE_REQ_USB_DEBUG_STATUS: {
        static hbprobe_usb_debug_status_t status;
        status.magic = HBPROBE_USB_DEBUG_STATUS_MAGIC;
        status.version = 1;
        status.reserved = 0;
        status.mounted = tud_mounted() ? 1U : 0U;
        status.suspended = tud_suspended() ? 1U : 0U;
        status.ready = tud_ready() ? 1U : 0U;
        status.speed = tud_speed_get();
        status.vendor_open_mask = s_vendor_open_mask;
        status.reset_count = s_usb_debug_reset_count;
        status.open_calls = s_usb_debug_open_calls;
        status.open_failures = s_usb_debug_open_failures;
        status.dap_open_calls = s_usb_debug_dap_open_calls;
        status.bridge_open_calls = s_usb_debug_bridge_open_calls;
        status.la_open_calls = s_usb_debug_la_open_calls;
        status.last_open_itf = s_usb_debug_last_open_itf;
        status.last_open_num_eps = s_usb_debug_last_open_num_eps;
        status.last_open_return_len = s_usb_debug_last_open_return_len;
        status.last_open_failed_ep = s_usb_debug_last_open_failed_ep;
        status.opened_out_ep_mask = s_usb_debug_opened_out_ep_mask;
        status.opened_in_ep_mask = s_usb_debug_opened_in_ep_mask;
        return tud_control_xfer(rhport, request, &status, sizeof(status));
    }

    case HBPROBE_REQ_USB_DWC2_STATUS: {
        static hbprobe_usb_dwc2_status_t status;
        hbprobe_usb_dwc2_get_status(rhport, &status);
        return tud_control_xfer(rhport, request, &status, sizeof(status));
    }

    case HBPROBE_REQ_SET_CDC_MODE:
        if (request->wValue <= HBPROBE_CDC_MODE_BIDIR) {
            hbprobe_cdc_mode_t next_mode = (hbprobe_cdc_mode_t)request->wValue;
            if (cdc_source_mode_active(next_mode) && !source_tx_buffer_prepare()) {
                next_mode = HBPROBE_CDC_MODE_UART;
            }
            s_cdc_mode = next_mode;
        } else {
            s_cdc_mode = HBPROBE_CDC_MODE_UART;
        }
        source_tx_buffer_release_if_unused();
        return tud_control_status(rhport, request);

    case HBPROBE_REQ_SET_SWO_SYNTHETIC:
        hbprobe_swo_set_synthetic(request->wValue != 0);
        return tud_control_status(rhport, request);

    case HBPROBE_REQ_SET_SWO_RX_BACKEND:
        hbprobe_swo_set_rx_backend((uint8_t)request->wValue);
        return tud_control_status(rhport, request);

    case HBPROBE_REQ_SET_SWD_SPI_ACCEL:
#if HBPROBE_ENABLE_DSI_TX
        if (hbprobe_dsi_tx_blocks_fpga_mutation()) {
            return false;
        }
#endif
        hbprobe_swd_spi_accel_set((request->wValue & 1U) != 0,
                                  ((uint32_t)(request->wValue >> 1) << 16) |
                                  request->wIndex);
        return tud_control_status(rhport, request);

    case HBPROBE_REQ_SET_SWD_IO_MODE:
#if HBPROBE_ENABLE_DSI_TX
        if (hbprobe_dsi_tx_blocks_fpga_mutation()) {
            return false;
        }
#endif
        hbprobe_swd_io_mode_set((hbprobe_swd_io_mode_t)(request->wValue & 0x0FU),
                                ((uint32_t)(request->wValue >> 4) << 16) |
                                request->wIndex);
        return tud_control_status(rhport, request);

    case HBPROBE_REQ_SET_SWD_DELAY:
        hbprobe_swd_delay_override_set((uint32_t)(request->wValue & 0x0FU),
                                       ((uint32_t)(request->wValue >> 4) << 16) |
                                       request->wIndex);
        return tud_control_status(rhport, request);

    case HBPROBE_REQ_GET_SWD_DELAY: {
        static hbprobe_swd_delay_status_t status;
        hbprobe_swd_delay_override_get(&status);
        return tud_control_xfer(rhport, request, &status, sizeof(status));
    }

#if HBPROBE_ENABLE_PSRAM_BENCHMARKS
    case HBPROBE_REQ_PSRAM_BENCH: {
        static hbprobe_psram_bench_result_t result;
        uint32_t buffer_bytes = (uint32_t)request->wValue * 1024U;
        if (buffer_bytes == 0U) {
            buffer_bytes = 8U * 1024U * 1024U;
        }
        const uint32_t iterations = request->wIndex & 0x00FFU;
        uint32_t dma_burst_size = (request->wIndex >> 8) & 0x007FU;
        if (dma_burst_size == 0U) {
            dma_burst_size = s_psram_bench_dma_burst_size;
        }
        const bool verify = (request->wIndex & 0x8000U) != 0U;
        hbprobe_psram_bench(buffer_bytes, iterations, dma_burst_size,
                            s_psram_bench_chunk_bytes,
                            s_psram_bench_dma_transfer_bytes,
                            s_psram_bench_alignment_bytes,
                            s_psram_bench_dma_outstanding,
                            s_psram_bench_page_cross,
                            verify, &result);
        return tud_control_xfer(rhport, request, &result, sizeof(result));
    }

    case HBPROBE_REQ_PSRAM_BENCH_CONFIG:
        switch (request->wValue) {
        case 1:
            s_psram_bench_chunk_bytes = request->wIndex;
            break;
        case 2:
            s_psram_bench_dma_transfer_bytes = request->wIndex;
            break;
        case 3:
            s_psram_bench_alignment_bytes = request->wIndex;
            break;
        case 4:
            s_psram_bench_dma_outstanding = request->wIndex;
            break;
        case 5:
            s_psram_bench_page_cross = request->wIndex != 0U;
            break;
        case 6:
            s_psram_bench_dma_burst_size = request->wIndex;
            break;
        case 7:
            s_psram_dma_ring_direction = request->wIndex;
            break;
        case 8:
            s_psram_dma_ring_descriptor_bytes = request->wIndex;
            break;
        case 9:
            s_psram_dma_ring_data_burst_bytes = request->wIndex;
            break;
        case 10:
            /* GDMA config_transfer() enables descriptor burst unconditionally. */
            break;
        case 11:
            s_psram_dma_ring_link_in_psram = request->wIndex != 0U;
            break;
        case 12:
            s_psram_dma_ring_priority = request->wIndex;
            break;
        case 13:
            s_psram_dma_ring_weight = request->wIndex;
            break;
        default:
            return false;
        }
        return tud_control_status(rhport, request);

    case HBPROBE_REQ_PSRAM_DMA_RING_BENCH: {
        static hbprobe_psram_dma_ring_bench_result_t result;
        uint32_t buffer_bytes = (uint32_t)request->wValue * 1024U;
        if (buffer_bytes == 0U) {
            buffer_bytes = 8U * 1024U * 1024U;
        }
        const uint32_t iterations = request->wIndex & 0x00FFU;
        const bool verify = (request->wIndex & 0x8000U) != 0U;
        hbprobe_psram_dma_ring_bench(buffer_bytes, iterations, verify, &result);
        return tud_control_xfer(rhport, request, &result, sizeof(result));
    }

    case HBPROBE_REQ_PSRAM_DMA2D_BENCH: {
        static hbprobe_psram_dma_ring_bench_result_t result;
        uint32_t buffer_bytes = (uint32_t)request->wValue * 1024U;
        if (buffer_bytes == 0U) {
            buffer_bytes = 8U * 1024U * 1024U;
        }
        const uint32_t iterations = request->wIndex & 0x00FFU;
        const bool verify = (request->wIndex & 0x8000U) != 0U;
        hbprobe_psram_dma2d_bench(buffer_bytes, iterations, verify, &result);
        return tud_control_xfer(rhport, request, &result, sizeof(result));
    }
#else
    case HBPROBE_REQ_PSRAM_BENCH:
    case HBPROBE_REQ_PSRAM_BENCH_CONFIG:
    case HBPROBE_REQ_PSRAM_DMA_RING_BENCH:
    case HBPROBE_REQ_PSRAM_DMA2D_BENCH:
        return false;
#endif

    case HBPROBE_REQ_DEDIC_IO_BENCH: {
#if HBPROBE_ENABLE_DEDICATED_IO_BENCHMARKS
#if HBPROBE_ENABLE_DSI_TX
        if (hbprobe_dsi_tx_blocks_fpga_mutation()) {
            return false;
        }
#endif
        static hbprobe_dedic_io_bench_info_t info;
        hbprobe_dedic_io_bench_run(request->wValue, request->wIndex, &info);
        return tud_control_xfer(rhport, request, &info, sizeof(info));
#else
        return false;
#endif
    }

    case HBPROBE_REQ_DEDIC_IO_ALIGN_BENCH: {
#if HBPROBE_ENABLE_DEDICATED_IO_BENCHMARKS
#if HBPROBE_ENABLE_DSI_TX
        if (hbprobe_dsi_tx_blocks_fpga_mutation()) {
            return false;
        }
#endif
        static hbprobe_dedic_io_bench_info_t info;
        hbprobe_dedic_io_align_bench_run(request->wValue, request->wIndex, &info);
        return tud_control_xfer(rhport, request, &info, sizeof(info));
#else
        return false;
#endif
    }

    case HBPROBE_REQ_PSRAM_REG_DUMP: {
        static hbprobe_psram_reg_dump_t dump;
        hbprobe_psram_reg_dump(&dump);
        return tud_control_xfer(rhport, request, &dump, sizeof(dump));
    }

    case HBPROBE_REQ_GET_SWD_SPI_STATUS: {
        static hbprobe_swd_spi_status_t status;
        hbprobe_swd_spi_get_status(&status);
        return tud_control_xfer(rhport, request, &status, sizeof(status));
    }

    case HBPROBE_REQ_GET_DAP_QUEUE_STATUS: {
        static DAP_queue_status_t status;
        DAP_queue_get_status(&s_dap_cmd_queue, &status);
        return tud_control_xfer(rhport, request, &status, sizeof(status));
    }

    case HBPROBE_REQ_GET_DAP_PROFILE_STATUS: {
        static hbprobe_profile_status_t status;
        hbprobe_profile_get_status(&status);
        return tud_control_xfer(rhport, request, &status, sizeof(status));
    }

    case HBPROBE_REQ_LA_START:
    case HBPROBE_REQ_LA_STOP:
    case HBPROBE_REQ_LA_STATUS:
    case HBPROBE_REQ_LA_RESET:
    case HBPROBE_REQ_LA_DEBUG_CAPTURE_START:
    case HBPROBE_REQ_LA_DEBUG_CAPTURE_CLEAR:
    case HBPROBE_REQ_LA_DEBUG_CAPTURE_INFO:
    case HBPROBE_REQ_LA_DEBUG_CAPTURE_READ:
    case HBPROBE_REQ_LA_LOOPBACK_SET:
    case HBPROBE_REQ_LA_LOOPBACK_INFO:
    case HBPROBE_REQ_LA_PATTERN_START:
    case HBPROBE_REQ_LA_PATTERN_STOP:
    case HBPROBE_REQ_LA_PATTERN_INFO:
    case HBPROBE_REQ_LA_PACK_BENCH:
    case HBPROBE_REQ_LA_BENCH_RX_COUNT_START:
    case HBPROBE_REQ_LA_BENCH_RX_MEMCPY_START:
    case HBPROBE_REQ_LA_BENCH_RX_STOP:
    case HBPROBE_REQ_LA_RAW_MEM_SET_BUFFER:
    case HBPROBE_REQ_LA_RAW_MEM_COUNT_START:
    case HBPROBE_REQ_LA_RAW_MEM_COPY_START:
    case HBPROBE_REQ_LA_RAW_MEM_STOP:
    case HBPROBE_REQ_LA_RAW_MEM_SET_TARGET:
    case HBPROBE_REQ_LA_RAW_MEM_SET_RX_BYTES:
    case HBPROBE_REQ_LA_RAW_MEM_DIRECT_INTERNAL_START:
    case HBPROBE_REQ_LA_RAW_MEM_DIRECT_PSRAM_START:
    case HBPROBE_REQ_LA_RAW_MEM_SET_DIRECT_BUFFER:
    case HBPROBE_REQ_LA_RAW_MEM_SET_SETUP_ONLY:
    case HBPROBE_REQ_LA_PATTERN_CLOCK_START:
    case HBPROBE_REQ_LA_PATTERN_CLOCK_STOP:
    case HBPROBE_REQ_LA_RAW_MEM_READ:
    case HBPROBE_REQ_LA_GPIO_TRIGGER_START:
    case HBPROBE_REQ_LA_GPIO_TRIGGER_STOP:
    case HBPROBE_REQ_LA_GPIO_TRIGGER_SET_POST_BYTES:
    case HBPROBE_REQ_LA_RAW_MEM_RELEASE:
    case HBPROBE_REQ_LA_RLE_BENCH_CONFIG:
    case HBPROBE_REQ_LA_RLE_BENCH:
    case HBPROBE_REQ_LA_RAW_MEM_SET_FORMAT:
    case HBPROBE_REQ_LA_WORD_RLE_BENCH_CONFIG:
    case HBPROBE_REQ_LA_WORD_RLE_BENCH:
    case HBPROBE_REQ_LA_COMP_POLICY:
    case HBPROBE_REQ_LA_EP_IN_BENCH_CONFIG:
    case HBPROBE_REQ_LA_EP_IN_BENCH_START:
    case HBPROBE_REQ_LA_EP_IN_BENCH_STOP:
    case HBPROBE_REQ_LA_EP_IN_BENCH_STATUS:
    case HBPROBE_REQ_LA_PRLE_BENCH_CONFIG:
    case HBPROBE_REQ_LA_PRLE_BENCH_START:
    case HBPROBE_REQ_LA_PRLE_BENCH_STOP:
    case HBPROBE_REQ_LA_PRLE_BENCH_STATUS:
    case HBPROBE_REQ_LA_PRLE_BENCH_READ:
    case HBPROBE_REQ_LA_PRLE_STREAM_START:
    case HBPROBE_REQ_LA_PRLE_STREAM_STOP:
    case HBPROBE_REQ_LA_PRLE_CHANNEL_MAP:
    case HBPROBE_REQ_LA_RAW_MEM_SET_CLOCK:
    case HBPROBE_REQ_LA_PARLIO_RAW_DEBUG_CONFIG:
    case HBPROBE_REQ_LA_PARLIO_RAW_DEBUG_START:
    case HBPROBE_REQ_LA_PARLIO_RAW_DEBUG_INFO:
    case HBPROBE_REQ_LA_PARLIO_RAW_DEBUG_READ:
    case HBPROBE_REQ_LA_PARLIO_RAW_DEBUG_CLEAR:
    case HBPROBE_REQ_LA_BS_VERIFY_CONFIG:
    case HBPROBE_REQ_LA_BS_VERIFY_START:
    case HBPROBE_REQ_LA_BS_VERIFY_INFO:
    case HBPROBE_REQ_LA_BS_VERIFY_READ:
    case HBPROBE_REQ_LA_BS_VERIFY_CLEAR:
    case HBPROBE_REQ_LA_BS_STANDALONE_DEBUG_CONFIG:
    case HBPROBE_REQ_LA_BS_STANDALONE_DEBUG_START:
    case HBPROBE_REQ_LA_BS_STANDALONE_DEBUG_INFO:
    case HBPROBE_REQ_LA_BS_STANDALONE_DEBUG_READ:
    case HBPROBE_REQ_LA_BS_STANDALONE_DEBUG_CLEAR:
    case HBPROBE_REQ_LA_SUBMIT_DEBUG_CONFIG:
    case HBPROBE_REQ_LA_SUBMIT_DEBUG_START:
    case HBPROBE_REQ_LA_SUBMIT_DEBUG_INFO:
    case HBPROBE_REQ_LA_SUBMIT_DEBUG_READ:
    case HBPROBE_REQ_LA_SUBMIT_DEBUG_CLEAR:
    case HBPROBE_REQ_LA_HW_PATTERN_CONFIG:
    case HBPROBE_REQ_LA_HW_PATTERN_START:
    case HBPROBE_REQ_LA_HW_PATTERN_STOP:
    case HBPROBE_REQ_LA_HW_PATTERN_INFO:
        return hbprobe_la_control_xfer_cb(rhport, stage, request);

    case HBPROBE_REQ_LA_CHMAJOR_BENCH_CONFIG:
    case HBPROBE_REQ_LA_CHMAJOR_BENCH_START:
    case HBPROBE_REQ_LA_CHMAJOR_BENCH_STATUS:
    case HBPROBE_REQ_LA_CHMAJOR_BENCH_CLEAR:
        return hb_la_chmajor_bench_control_xfer_cb(rhport, stage, request);

    case HBPROBE_REQ_GPIO_TOGGLE_BENCH:
#if HBPROBE_ENABLE_DSI_TX
        if (hbprobe_dsi_tx_blocks_fpga_mutation()) {
            return false;
        }
#endif
        hbprobe_gpio_toggle_bench(((uint32_t)request->wValue << 16) | request->wIndex);
        return tud_control_status(rhport, request);

    case HBPROBE_REQ_GPIO_PIN_TEST: {
#if HBPROBE_ENABLE_DSI_TX
        if (hbprobe_dsi_tx_blocks_fpga_mutation()) {
            return false;
        }
#endif
        esp_err_t ret = hbprobe_gpio_pin_test(request->wValue, request->wIndex);
        return ret == ESP_OK ? tud_control_status(rhport, request) : false;
    }

    case HBPROBE_REQ_GPIO_PIN_READ: {
#if HBPROBE_ENABLE_DSI_TX
        if (hbprobe_dsi_tx_blocks_fpga_mutation()) {
            return false;
        }
#endif
        static hbprobe_gpio_pin_read_info_t info;
        esp_err_t ret = hbprobe_gpio_pin_read(request->wValue, &info);
        return ret == ESP_OK ? tud_control_xfer(rhport, request, &info, sizeof(info)) : false;
    }

    case HBPROBE_REQ_BOOT_ROM_EP0:
        return hbprobe_boot_rom_request() ? tud_control_status(rhport, request) : false;

    case HBPROBE_REQ_SET_DAP_PROFILE:
        hbprobe_profile_set((request->wValue & 1U) != 0U,
                            (uint32_t)request->wIndex |
                            ((request->wValue & 2U) != 0U ? 0x80000000U : 0U));
        return tud_control_status(rhport, request);

    case HBPROBE_REQ_MS_OS_20:
        return tud_control_xfer(rhport, request,
                                (void *)hbprobe_usb_ms_os_20_descriptor(),
                                hbprobe_usb_ms_os_20_descriptor_len());

    default:
        return false;
    }
}

void tud_vendor_rx_cb(uint8_t itf, const uint8_t *buffer, uint16_t bufsize)
{
    (void)itf;

    hbprobe_mode_t mode = s_mode;
    if (mode == HBPROBE_MODE_SINK) {
        s_stats.rx_bytes += bufsize;
        s_stats.rx_packets++;
        return;
    }

    if (mode == HBPROBE_MODE_ECHO) {
        s_stats.rx_bytes += bufsize;
        s_stats.rx_packets++;

        uint32_t off = 0;
        while (off < bufsize) {
            uint32_t written = tud_vendor_n_write(USB_ITF, buffer + off, bufsize - off);
            if (written == 0) {
                s_stats.rx_dropped += bufsize - off;
                break;
            }
            off += written;
            s_stats.tx_bytes += written;
        }
        if (off > 0) {
            tud_vendor_n_write_flush(USB_ITF);
            s_stats.tx_packets++;
        }
    }
}

void IRAM_ATTR tud_vendor_tx_cb(uint8_t itf, uint32_t sent_bytes)
{
    (void)itf;
    (void)sent_bytes;
    source_submit_ep(HBPROBE_BULK_EP_IN);
}

static void la_init(void)
{
}

static bool la_deinit(void)
{
    return true;
}

static void la_reset(uint8_t rhport)
{
    (void)rhport;
    s_vendor_open_mask = 0;
    s_usb_debug_reset_count++;
    DAP_queue_init(&s_dap_cmd_queue);
    s_dap_response_idle = true;
    s_source_tx_inflight_ep_mask = 0U;
    hbprobe_usb_stream_owner_release(HBPROBE_USB_STREAM_OWNER_SOURCE);
    hbprobe_la_usb_reset();
#if HBPROBE_ENABLE_CSI_CAPTURE
    hbprobe_csi_capture_usb_reset();
#endif
#if HBPROBE_ENABLE_DSI_TX
    hbprobe_dsi_tx_request_stop();
#endif
    hbprobe_la_set_usb_open(false);
}

static bool vendor_itf_supported(uint8_t itf)
{
    return itf == DAP_ITF || itf == BRIDGE_ITF || itf == LA_ITF;
}

static uint32_t vendor_itf_bit(uint8_t itf)
{
    if (itf == DAP_ITF) {
        return DAP_OPEN_BIT;
    }
    if (itf == BRIDGE_ITF) {
        return BRIDGE_OPEN_BIT;
    }
    if (itf == LA_ITF) {
        return LA_OPEN_BIT;
    }
    return 0;
}

static bool vendor_ep_supported(uint8_t ep_addr)
{
    return ep_addr == HBPROBE_BULK_EP_OUT ||
           ep_addr == HBPROBE_BULK_EP_IN ||
           ep_addr == HBPROBE_BRIDGE_EP_OUT ||
           ep_addr == HBPROBE_BRIDGE_EP_IN ||
           ep_addr == HBPROBE_BRIDGE_EP_OUT1 ||
           ep_addr == HBPROBE_BRIDGE_EP_IN1 ||
           ep_addr == HBPROBE_LA_EP_OUT ||
           ep_addr == HBPROBE_LA_EP_IN0 ||
           ep_addr == HBPROBE_LA_EP_IN1;
}

static uint16_t la_open(uint8_t rhport, tusb_desc_interface_t const *desc_intf, uint16_t max_len)
{
    if (!vendor_itf_supported(desc_intf->bInterfaceNumber)) {
        return 0;
    }

    s_usb_debug_open_calls++;
    s_usb_debug_last_open_itf = desc_intf->bInterfaceNumber;
    s_usb_debug_last_open_num_eps = desc_intf->bNumEndpoints;
    s_usb_debug_last_open_return_len = 0;
    s_usb_debug_last_open_failed_ep = 0;
    if (desc_intf->bInterfaceNumber == DAP_ITF) {
        s_usb_debug_dap_open_calls++;
    } else if (desc_intf->bInterfaceNumber == BRIDGE_ITF) {
        s_usb_debug_bridge_open_calls++;
    } else if (desc_intf->bInterfaceNumber == LA_ITF) {
        s_usb_debug_la_open_calls++;
    }

    uint8_t const *p_desc = (uint8_t const *)desc_intf + desc_intf->bLength;
    uint8_t const *desc_end = (uint8_t const *)desc_intf + max_len;

    while (p_desc + 1 < desc_end) {
        uint8_t const len = p_desc[0];
        uint8_t const type = p_desc[1];
        if (len == 0 || p_desc + len > desc_end) {
            s_usb_debug_open_failures++;
            return 0;
        }
        if (type == TUSB_DESC_INTERFACE) {
            break;
        }
        if (type == TUSB_DESC_ENDPOINT) {
            tusb_desc_endpoint_t const *desc_ep = (tusb_desc_endpoint_t const *)p_desc;
            if (vendor_ep_supported(desc_ep->bEndpointAddress)) {
                if (!usbd_edpt_open(rhport, desc_ep)) {
                    s_usb_debug_last_open_failed_ep = desc_ep->bEndpointAddress;
                    s_usb_debug_open_failures++;
                    return 0;
                }
                if (tu_edpt_dir(desc_ep->bEndpointAddress) == TUSB_DIR_IN) {
                    s_usb_debug_opened_in_ep_mask |= BIT(desc_ep->bEndpointAddress & 0x0FU);
                } else {
                    s_usb_debug_opened_out_ep_mask |= BIT(desc_ep->bEndpointAddress & 0x0FU);
                }
            }
        }
        p_desc += len;
    }

    s_vendor_open_mask |= vendor_itf_bit(desc_intf->bInterfaceNumber);
    if (desc_intf->bInterfaceNumber == LA_ITF) {
        hbprobe_la_set_usb_open(true);
    }
    sink_submit_all_out();
    s_usb_debug_last_open_return_len = (uint16_t)(p_desc - (uint8_t const *)desc_intf);
    return (uint16_t)s_usb_debug_last_open_return_len;
}

static bool la_control_xfer_cb(uint8_t rhport, uint8_t stage,
                               tusb_control_request_t const *request)
{
    return tud_vendor_control_xfer_cb(rhport, stage, request);
}

static bool IRAM_ATTR la_xfer_cb(uint8_t rhport, uint8_t ep_addr,
                                 xfer_result_t result, uint32_t xferred_bytes)
{
    (void)rhport;
    (void)result;

    if (ep_addr == HBPROBE_BULK_EP_IN ||
        ep_addr == HBPROBE_BRIDGE_EP_IN ||
        ep_addr == HBPROBE_BRIDGE_EP_IN1 ||
        ep_addr == HBPROBE_LA_EP_IN0 ||
        ep_addr == HBPROBE_LA_EP_IN1) {
        const uint32_t ep_bit = BIT(ep_addr & 0x0FU);
        const bool source_tx_complete = (s_source_tx_inflight_ep_mask & ep_bit) != 0U;
        if (source_tx_complete) {
            s_source_tx_inflight_ep_mask &= ~ep_bit;
        }
        trace_pulse(TRACE_GPIO_DONE);
        const bool la_in_ep = ep_addr == HBPROBE_LA_EP_IN0 ||
                              ep_addr == HBPROBE_LA_EP_IN1;
        const hbprobe_usb_stream_owner_t stream_owner =
            la_in_ep ? hbprobe_usb_stream_owner_get() :
                       HBPROBE_USB_STREAM_OWNER_NONE;
#if HBPROBE_ENABLE_CSI_CAPTURE
        if (la_in_ep && stream_owner == HBPROBE_USB_STREAM_OWNER_CSI_E3 &&
            hbprobe_csi_capture_usb_in_complete(ep_addr, xferred_bytes)) {
            return true;
        }
#endif
        if (la_in_ep && stream_owner == HBPROBE_USB_STREAM_OWNER_LA_PRLE &&
            hbprobe_la_usb_in_complete(ep_addr, xferred_bytes)) {
            return true;
        } else if (ep_addr == HBPROBE_BULK_EP_IN && s_mode != HBPROBE_MODE_SOURCE) {
            if (s_raw_dap_response_inflight) {
                s_raw_dap_response_inflight = false;
                sink_submit_out_ep(HBPROBE_BULK_EP_OUT);
            } else {
                DAP_queue_release_sent_buf(&s_dap_cmd_queue);
                if (!dap_send_next_response()) {
                    sink_submit_out_ep(HBPROBE_BULK_EP_OUT);
                } else if (DAP_queue_can_receive(&s_dap_cmd_queue)) {
                    sink_submit_out_ep(HBPROBE_BULK_EP_OUT);
                }
            }
        } else {
            source_submit_ep(ep_addr);
        }
        if (source_tx_complete) {
            const uint32_t la_ep_mask = BIT(HBPROBE_LA_EP_IN0 & 0x0fU) |
                                        BIT(HBPROBE_LA_EP_IN1 & 0x0fU);
            if (s_mode != HBPROBE_MODE_SOURCE &&
                (s_source_tx_inflight_ep_mask & la_ep_mask) == 0U) {
                hbprobe_usb_stream_owner_release(
                    HBPROBE_USB_STREAM_OWNER_SOURCE);
            }
            source_tx_buffer_release_if_unused();
        }
    } else if (ep_addr == HBPROBE_BULK_EP_OUT ||
               ep_addr == HBPROBE_BRIDGE_EP_OUT ||
               ep_addr == HBPROBE_BRIDGE_EP_OUT1 ||
               ep_addr == HBPROBE_LA_EP_OUT) {
        if (ep_addr == HBPROBE_LA_EP_OUT && s_mode != HBPROBE_MODE_SINK && s_mode != HBPROBE_MODE_ECHO) {
            (void)hbprobe_la_usb_out_complete(ep_addr, xferred_bytes);
            sink_submit_out_ep(ep_addr);
            return true;
        }
        if (ep_addr == HBPROBE_BULK_EP_OUT &&
            s_mode != HBPROBE_MODE_SINK && s_mode != HBPROBE_MODE_ECHO) {
            uint8_t *response_buf = NULL;
            uint16_t response_len = 0;
            uint32_t t_start = hbprobe_profile_stamp();
            esp_err_t rx_sync = esp_cache_msync(s_rx_dap_buf, cache_sync_len(xferred_bytes),
                                                ESP_CACHE_MSYNC_FLAG_TYPE_DATA |
                                                ESP_CACHE_MSYNC_FLAG_DIR_M2C);
            uint32_t t_msync = hbprobe_profile_stamp();
            if (rx_sync != ESP_OK) {
                trace_pulse(TRACE_GPIO_ERROR);
            }

            if (xferred_bytes > 0U && s_rx_dap_buf[0] == ID_DAP_Vendor15) {
#if HBPROBE_ENABLE_DSI_TX
                if (hbprobe_dsi_tx_blocks_fpga_mutation()) {
                    if (!hbprobe_dap_send_dsi_busy(s_rx_dap_buf[0])) {
                        trace_pulse(TRACE_GPIO_ERROR);
                        sink_submit_out_ep(ep_addr);
                    }
                    return true;
                }
#endif
                if (!hbprobe_raw_mem_block_execute(s_rx_dap_buf, xferred_bytes)) {
                    trace_pulse(TRACE_GPIO_ERROR);
                    sink_submit_out_ep(ep_addr);
                }
                return true;
            }

            if (xferred_bytes > 0U && s_rx_dap_buf[0] == HBPROBE_GOWIN_PROG_USB_CMD) {
                if (!hbprobe_gowin_prog_send_response(s_rx_dap_buf, xferred_bytes)) {
                    trace_pulse(TRACE_GPIO_ERROR);
                    sink_submit_out_ep(ep_addr);
                }
                return true;
            }

#if HBPROBE_ENABLE_DSI_TX
            if (xferred_bytes > 0U &&
                hbprobe_dsi_tx_blocks_fpga_mutation() &&
                !hbprobe_dap_command_safe_while_dsi(s_rx_dap_buf[0])) {
                if (!hbprobe_dap_send_dsi_busy(s_rx_dap_buf[0])) {
                    trace_pulse(TRACE_GPIO_ERROR);
                    sink_submit_out_ep(ep_addr);
                }
                return true;
            }
#endif

            size_t dap_req_len = xferred_bytes;
            if (dap_req_len > DAP_PACKET_SIZE) {
                dap_req_len = DAP_PACKET_SIZE;
            }
            memcpy(s_dap_req_shadow, s_rx_dap_buf, dap_req_len);

            bool out_rearmed_early = false;
            if (s_dap_cmd_queue.free_count > 1U) {
                sink_submit_out_ep(ep_addr);
                out_rearmed_early = true;
            }

            uint8_t dap_cmd = dap_req_len > 0 ? s_dap_req_shadow[0] : 0xFFU;
            (void)hbprobe_profile_packet_begin(dap_cmd);
            uint32_t t_exec_start = hbprobe_profile_stamp();
            if (!DAP_queue_execute_buf(&s_dap_cmd_queue, s_dap_req_shadow, dap_req_len, &response_buf)) {
                trace_pulse(TRACE_GPIO_ERROR);
            } else {
                uint32_t last_idx = (s_dap_cmd_queue.recv_idx + DAP_PACKET_COUNT - 1U) % DAP_PACKET_COUNT;
                response_len = s_dap_cmd_queue.resp_size[last_idx];
                if (s_dap_response_idle) {
                    (void)dap_send_next_response();
                }
            }
            uint32_t t_exec_done = hbprobe_profile_stamp();

            if (!out_rearmed_early && DAP_queue_can_receive(&s_dap_cmd_queue)) {
                sink_submit_out_ep(ep_addr);
            }
            uint32_t t_done = hbprobe_profile_stamp();
            hbprobe_profile_packet_end(dap_cmd,
                                       (uint16_t)xferred_bytes,
                                       response_len,
                                       t_msync - t_start,
                                       t_exec_done - t_exec_start,
                                       t_done - t_exec_done,
                                       t_done - t_start,
                                       s_dap_cmd_queue.free_count,
                                       s_dap_cmd_queue.send_count);
        } else if (s_mode == HBPROBE_MODE_SINK || s_mode == HBPROBE_MODE_ECHO) {
            s_stats.rx_bytes += xferred_bytes;
            s_stats.rx_packets++;
            sink_submit_out_ep(ep_addr);
        } else {
            sink_submit_out_ep(ep_addr);
        }
    }
    return true;
}

usbd_class_driver_t const *usbd_app_driver_get_cb(uint8_t *driver_count)
{
    static usbd_class_driver_t const s_driver[] = {
        {
            .name = "HBProbe LA",
            .init = la_init,
            .deinit = la_deinit,
            .reset = la_reset,
            .open = la_open,
            .control_xfer_cb = la_control_xfer_cb,
            .xfer_cb = la_xfer_cb,
            .xfer_isr = NULL,
            .sof = NULL,
        },
    };

    *driver_count = sizeof(s_driver) / sizeof(s_driver[0]);
    return s_driver;
}

static void bulk_worker_task(void *arg)
{
    (void)arg;
    int64_t last_log_us = esp_timer_get_time();
    uint64_t last_rx = 0;
    uint64_t last_tx = 0;

    while (true) {
        if (s_vendor_open_mask == 0) {
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }

        hbprobe_mode_t mode = s_mode;

        if (mode == HBPROBE_MODE_SINK) {
            taskYIELD();
        } else if (mode == HBPROBE_MODE_ECHO) {
            while (tud_vendor_n_available(USB_ITF) > 0) {
                uint32_t n = tud_vendor_n_read(USB_ITF, s_rx_dap_buf, sizeof(s_rx_dap_buf));
                if (n == 0) {
                    break;
                }
                s_stats.rx_bytes += n;
                s_stats.rx_packets++;

                if (mode == HBPROBE_MODE_ECHO) {
                    uint32_t off = 0;
                    while (off < n) {
                        uint32_t can_write = tud_vendor_n_write_available(USB_ITF);
                        if (can_write == 0) {
                            tud_vendor_n_write_flush(USB_ITF);
                            taskYIELD();
                            continue;
                        }
                        uint32_t chunk = n - off;
                        if (chunk > can_write) {
                            chunk = can_write;
                        }
                        uint32_t written = tud_vendor_n_write(USB_ITF, s_rx_dap_buf + off, chunk);
                        off += written;
                        s_stats.tx_bytes += written;
                        if (written == 0) {
                            taskYIELD();
                        }
                    }
                    tud_vendor_n_write_flush(USB_ITF);
                    s_stats.tx_packets++;
                }
            }
        }

        vTaskDelay(pdMS_TO_TICKS(1));

        int64_t now_us = esp_timer_get_time();
        if (now_us - last_log_us >= 1000000) {
            uint64_t rx_delta = s_stats.rx_bytes - last_rx;
            uint64_t tx_delta = s_stats.tx_bytes - last_tx;
            ESP_LOGI(TAG, "mode=%u speed=%u rx=%" PRIu64 " B/s tx=%" PRIu64 " B/s",
                     (unsigned)s_mode, (unsigned)tud_speed_get(), rx_delta, tx_delta);
            last_rx = s_stats.rx_bytes;
            last_tx = s_stats.tx_bytes;
            last_log_us = now_us;
        }
    }
}

void tud_cdc_line_coding_cb(uint8_t itf, cdc_line_coding_t const *p_line_coding)
{
    (void)itf;
    if (p_line_coding->bit_rate != 0) {
        uart_set_baudrate(TARGET_UART, p_line_coding->bit_rate);
    }
}

static void cdc_uart_task(void *arg)
{
    (void)arg;

    while (true) {
        hbprobe_cdc_mode_t cdc_mode = s_cdc_mode;

        while (tud_cdc_available() > 0) {
            uint32_t n = tud_cdc_read(s_cdc_rx_buf, sizeof(s_cdc_rx_buf));
            if (n == 0) {
                break;
            }
            s_stats.rx_bytes += n;
            if (cdc_mode == HBPROBE_CDC_MODE_UART) {
                int written = uart_write_bytes(TARGET_UART, s_cdc_rx_buf, n);
                if (written <= 0) {
                    s_stats.rx_dropped += n;
                }
            } else if (cdc_mode == HBPROBE_CDC_MODE_ECHO) {
                uint32_t off = 0;
                while (off < n) {
                    uint32_t avail = tud_cdc_write_available();
                    if (avail == 0) {
                        tud_cdc_write_flush();
                        vTaskDelay(pdMS_TO_TICKS(1));
                        continue;
                    }
                    uint32_t chunk = n - off;
                    if (chunk > avail) {
                        chunk = avail;
                    }
                    uint32_t written = tud_cdc_write(s_cdc_rx_buf + off, chunk);
                    off += written;
                    s_stats.tx_bytes += written;
                    if (written == 0) {
                        vTaskDelay(pdMS_TO_TICKS(1));
                    }
                }
                tud_cdc_write_flush();
            }
        }

        int got = 0;
        if (cdc_mode == HBPROBE_CDC_MODE_UART) {
            got = uart_read_bytes(TARGET_UART, s_cdc_tx_buf, sizeof(s_cdc_tx_buf), 0);
        } else if (cdc_mode == HBPROBE_CDC_MODE_SOURCE || cdc_mode == HBPROBE_CDC_MODE_BIDIR) {
            if (source_tx_buffer_prepare()) {
                memcpy(s_cdc_tx_buf, s_tx_buf, sizeof(s_cdc_tx_buf));
                got = sizeof(s_cdc_tx_buf);
            }
        }

        if (got > 0) {
            uint32_t off = 0;
            while (off < (uint32_t)got) {
                uint32_t avail = tud_cdc_write_available();
                if (avail == 0) {
                    tud_cdc_write_flush();
                    vTaskDelay(pdMS_TO_TICKS(1));
                    continue;
                }
                uint32_t chunk = (uint32_t)got - off;
                if (chunk > avail) {
                    chunk = avail;
                }
                uint32_t n = tud_cdc_write(s_cdc_tx_buf + off, chunk);
                off += n;
                s_stats.tx_bytes += n;
                if (n == 0) {
                    vTaskDelay(pdMS_TO_TICKS(1));
                }
            }
            tud_cdc_write_flush();
        } else {
            vTaskDelay(pdMS_TO_TICKS(1));
        }
    }
}

void app_main(void)
{
    board_power_init();
    board_default_gpio_init();
    hbprobe_profile_uart_init();

#if HBPROBE_ENABLE_OV2710_DIAG
    esp_err_t ov2710_probe_err = hbprobe_ov2710_probe_startup();
    ESP_LOGI(TAG, "OV2710 startup probe: %s", esp_err_to_name(ov2710_probe_err));
    if (ov2710_probe_err == ESP_OK) {
        ESP_LOGI(TAG, "OV2710 CSI test start: %s",
                 esp_err_to_name(hbprobe_ov2710_csi_test_start()));
    }
#endif

#if HBPROBE_PIN_TOGGLE_TEST
    pin_toggle_test_loop();
#endif

#if HBPROBE_TRACE_GPIO_ENABLE
    const gpio_config_t trace_gpio_config = {
        .pin_bit_mask = BIT64(TRACE_GPIO_SUBMIT) | BIT64(TRACE_GPIO_DONE) | BIT64(TRACE_GPIO_ERROR),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&trace_gpio_config));
    gpio_set_level(TRACE_GPIO_SUBMIT, 0);
    gpio_set_level(TRACE_GPIO_DONE, 0);
    gpio_set_level(TRACE_GPIO_ERROR, 0);
#endif

#if !HBPROBE_ENABLE_UVC_H264
    reset_stats();
    s_usb_debug_last_open_itf = 0xFFFFFFFFU;
    DAP_queue_init(&s_dap_cmd_queue);
    s_dap_response_idle = true;
    target_uart_init();
    hbprobe_swo_uart_init();
    hbprobe_dap_init();
    hbprobe_gowin_prog_init();
    ESP_ERROR_CHECK(hbprobe_la_init());
#if HBPROBE_ENABLE_DSI_TX
    hbprobe_dsi_tx_init();
#endif
#endif

    tinyusb_config_t tusb_cfg = TINYUSB_DEFAULT_CONFIG(device_event_handler);
    tusb_cfg.task = TINYUSB_TASK_CUSTOM(6144, 15, 1);
    tusb_cfg.descriptor.device = hbprobe_usb_device_descriptor();
    tusb_cfg.descriptor.qualifier = hbprobe_usb_qualifier_descriptor();
    tusb_cfg.descriptor.string = hbprobe_usb_string_descriptor();
    tusb_cfg.descriptor.string_count = hbprobe_usb_string_descriptor_count();
    tusb_cfg.descriptor.full_speed_config = hbprobe_usb_fs_config_descriptor();
    tusb_cfg.descriptor.high_speed_config = hbprobe_usb_hs_config_descriptor();

    ESP_ERROR_CHECK(tinyusb_driver_install(&tusb_cfg));
#if HBPROBE_ENABLE_UVC_H264
    ESP_ERROR_CHECK(hbprobe_uvc_h264_start());
#else
    xTaskCreatePinnedToCore(bulk_worker_task, "bulk_worker", 8192, NULL, 4, NULL, 0);
    xTaskCreatePinnedToCore(cdc_uart_task, "cdc_uart", 8192, NULL, 5, NULL, 0);
#endif
#if HBPROBE_ENABLE_UVC_H264
    ESP_LOGI(TAG, "HBProbe ESP32-P4 UVC camera ready");
#else
    ESP_LOGI(TAG, "HBProbe ESP32-P4 USB HS vendor bulk ready");
#endif
}
