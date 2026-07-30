/*
 * SPDX-FileCopyrightText: 2023-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <math.h>
#include "esp_lcd_mipi_dsi.h"
#include "esp_clk_tree.h"
#include "mipi_dsi_priv.h"

#define MIPI_DSI_DEFAULT_TIMEOUT_CLOCK_FREQ_MHZ 10
// TxClkEsc frequency must be configured between 2 and 20 MHz
#define MIPI_DSI_DEFAULT_ESCAPE_CLOCK_FREQ_MHZ  18
#define MIPI_DSI_PHY_READY_TIMEOUT_MS            500

/*
 * ESP-IDF 6.0.1's private esp_lcd_dsi_bus_t does not yet contain the PHY
 * clock-source tracking fields used by the guarded teardown below. Keep the
 * upstream object as the first member so every ESP-IDF consumer sees its
 * expected ABI, while this override retains the two values in a private tail.
 */
typedef struct {
    esp_lcd_dsi_bus_t upstream;
    soc_module_clk_t phy_pllref_clk_src;
    soc_module_clk_t phy_cfg_clk_src;
} hbprobe_lcd_dsi_bus_t;

static bool mipi_dsi_deadline_pending(TickType_t deadline,
                                      TickType_t timeout_ticks)
{
    const TickType_t remaining = deadline - xTaskGetTickCount();
    return remaining != 0 && remaining <= timeout_ticks;
}

esp_err_t esp_lcd_new_dsi_bus(const esp_lcd_dsi_bus_config_t *bus_config, esp_lcd_dsi_bus_handle_t *ret_bus)
{
    esp_err_t ret = ESP_OK;
    ESP_RETURN_ON_FALSE(bus_config && ret_bus, ESP_ERR_INVALID_ARG, TAG, "invalid argument");
    ESP_RETURN_ON_FALSE(bus_config->num_data_lanes <= MIPI_DSI_LL_MAX_DATA_LANES,
                        ESP_ERR_INVALID_ARG, TAG, "invalid number of data lanes %d", bus_config->num_data_lanes);
    ESP_RETURN_ON_FALSE(bus_config->lane_bit_rate_mbps >= MIPI_DSI_LL_MIN_PHY_MBPS &&
                        bus_config->lane_bit_rate_mbps <= MIPI_DSI_LL_MAX_PHY_MBPS, ESP_ERR_INVALID_ARG, TAG,
                        "invalid lane bit rate %.2f", bus_config->lane_bit_rate_mbps);

    // we don't use an bus allocator here, because different DSI bus uses different PHY.
    // And each PHY has its own associated PINs, which is not changeable.
    // So user HAS TO specify the bus ID by themselves, according to their PCB design.
    int bus_id = bus_config->bus_id;
    ESP_RETURN_ON_FALSE(bus_id >= 0 && bus_id < MIPI_DSI_LL_GET(BUS_NUM), ESP_ERR_INVALID_ARG, TAG, "invalid bus ID %d", bus_id);
    hbprobe_lcd_dsi_bus_t *tracked_bus =
        heap_caps_calloc(1, sizeof(hbprobe_lcd_dsi_bus_t), DSI_MEM_ALLOC_CAPS);
    ESP_RETURN_ON_FALSE(tracked_bus, ESP_ERR_NO_MEM, TAG, "no memory for DSI bus");
    esp_lcd_dsi_bus_t *dsi_bus = &tracked_bus->upstream;
    dsi_bus->bus_id = bus_id;
    tracked_bus->phy_pllref_clk_src = SOC_MOD_CLK_INVALID;
    tracked_bus->phy_cfg_clk_src = SOC_MOD_CLK_INVALID;

    // Enable the APB clock for accessing the DSI host and bridge registers
    PERIPH_RCC_ATOMIC() {
        mipi_dsi_ll_enable_bus_clock(bus_id, true);
        mipi_dsi_ll_reset_register(bus_id);
    }

    // if the clock source is not assigned, fallback to the default clock source
    mipi_dsi_phy_pllref_clock_source_t phy_clk_src = bus_config->phy_clk_src;
    if (phy_clk_src == 0) {
#if SOC_IS(ESP32P4) && HAL_CONFIG(CHIP_SUPPORT_MIN_REV) < 300
        phy_clk_src = MIPI_DSI_PHY_PLLREF_CLK_SRC_DEFAULT_LEGACY;
#else
        phy_clk_src = MIPI_DSI_PHY_PLLREF_CLK_SRC_DEFAULT;
#endif
    }
    ESP_GOTO_ON_ERROR(esp_clk_tree_enable_src((soc_module_clk_t)phy_clk_src, true), err, TAG, "clock source enable failed");
    tracked_bus->phy_pllref_clk_src = (soc_module_clk_t)phy_clk_src;

    // always use the default clock source for the DSI PHY configuration
    ESP_GOTO_ON_ERROR(esp_clk_tree_enable_src((soc_module_clk_t)MIPI_DSI_PHY_CFG_CLK_SRC_DEFAULT, true), err, TAG, "clock source enable failed");
    tracked_bus->phy_cfg_clk_src = (soc_module_clk_t)MIPI_DSI_PHY_CFG_CLK_SRC_DEFAULT;

    // enable the clock source for DSI PHY
    PERIPH_RCC_ATOMIC() {
        // set the DSI PHY configuration clock
        // the configuration clock is used for all modes except the shutdown mode
        mipi_dsi_ll_set_phy_config_clock_source(bus_id, MIPI_DSI_PHY_CFG_CLK_SRC_DEFAULT);
        mipi_dsi_ll_enable_phy_config_clock(bus_id, true);
        // set the DSI PHY PLL reference clock
        mipi_dsi_ll_set_phy_pllref_clock_source(bus_id, phy_clk_src);
        mipi_dsi_ll_set_phy_pll_ref_clock_div(bus_id, 1); // no division
        mipi_dsi_ll_enable_phy_pllref_clock(bus_id, true);
    }

#if CONFIG_PM_ENABLE
    // When MIPI DSI is working, we don't expect the clock source would be turned off
    esp_pm_lock_type_t pm_lock_type = ESP_PM_NO_LIGHT_SLEEP;
    ret  = esp_pm_lock_create(pm_lock_type, 0, "dsi_phy", &dsi_bus->pm_lock);
    ESP_GOTO_ON_ERROR(ret, err, TAG, "create PM lock failed");
    // before we configure the PLL, we want the clock source to be stable
    esp_pm_lock_acquire(dsi_bus->pm_lock);
#endif

    // if the number of data lanes is not assigned, fallback to the maximum number of data lanes
    int num_data_lanes = bus_config->num_data_lanes;
    if (num_data_lanes == 0) {
        num_data_lanes = MIPI_DSI_LL_MAX_DATA_LANES;
    }
    // initialize HAL context
    mipi_dsi_hal_config_t hal_config = {
        .bus_id = bus_id,
        .lane_bit_rate_mbps = bus_config->lane_bit_rate_mbps,
        .num_data_lanes = num_data_lanes,
    };
    mipi_dsi_hal_init(&dsi_bus->hal, &hal_config);
    mipi_dsi_hal_context_t *hal = &dsi_bus->hal;

    // get the frequency of the PHY clock source
    uint32_t phy_clk_src_freq_hz = 0;
    ESP_GOTO_ON_ERROR(esp_clk_tree_src_get_freq_hz(phy_clk_src, ESP_CLK_TREE_SRC_FREQ_PRECISION_CACHED,
                                                   &phy_clk_src_freq_hz), err, TAG, "get phy clock source frequency failed");
    // configure the PHY PLL
    mipi_dsi_hal_configure_phy_pll(hal, phy_clk_src_freq_hz, bus_config->lane_bit_rate_mbps);

    // wait for PHY initialization done
    const TickType_t ready_timeout_ticks =
        pdMS_TO_TICKS(MIPI_DSI_PHY_READY_TIMEOUT_MS);
    TickType_t ready_deadline = xTaskGetTickCount() + ready_timeout_ticks;
    while (!mipi_dsi_phy_ll_is_pll_locked(hal->host) &&
           mipi_dsi_deadline_pending(ready_deadline, ready_timeout_ticks)) {
        vTaskDelay(1);
    }
    ESP_GOTO_ON_FALSE(mipi_dsi_phy_ll_is_pll_locked(hal->host), ESP_ERR_TIMEOUT,
                      err, TAG, "DSI PHY PLL lock timeout");
    ready_deadline = xTaskGetTickCount() + ready_timeout_ticks;
    while (!mipi_dsi_phy_ll_are_lanes_stopped(hal->host, num_data_lanes) &&
           mipi_dsi_deadline_pending(ready_deadline, ready_timeout_ticks)) {
        vTaskDelay(1);
    }
    ESP_GOTO_ON_FALSE(mipi_dsi_phy_ll_are_lanes_stopped(hal->host, num_data_lanes), ESP_ERR_TIMEOUT,
                      err, TAG, "DSI PHY stop-state timeout");

    // initialize the DSI operation mode: command mode
    mipi_dsi_host_ll_enable_video_mode(hal->host, false);
    // set clock lane state: force HS keeps clock in high-speed mode continuously, auto lets the DSI host manage transitions
    mipi_dsi_host_ll_set_clock_lane_state(hal->host, bus_config->flags.clock_lane_force_hs ? MIPI_DSI_LL_CLOCK_LANE_STATE_HS : MIPI_DSI_LL_CLOCK_LANE_STATE_AUTO);
    // Set the time that is required by the clock and data lanes to go from high-speed to low-power and from low-power to high-speed
    mipi_dsi_phy_ll_set_switch_time(hal->host, 50, 104, 46, 128);

    // enable CRC reception and ECC reception, error correction, and reporting
    mipi_dsi_host_ll_enable_rx_crc(hal->host, true);
    mipi_dsi_host_ll_enable_rx_ecc(hal->host, true);
    // enable sending the EoTp packet at the end of each transmission for HS mode
    mipi_dsi_host_ll_enable_tx_eotp(hal->host, true, false);

    // Set the divider to get the Time Out clock, clock source is the high-speed byte clock
    mipi_dsi_host_ll_set_timeout_clock_division(hal->host, (uint32_t)roundf(bus_config->lane_bit_rate_mbps / 8.0f / MIPI_DSI_DEFAULT_TIMEOUT_CLOCK_FREQ_MHZ));
    // Set the divider to get the TX Escape clock, clock source is the high-speed byte clock
    const float byte_clock_mhz = bus_config->lane_bit_rate_mbps / 8.0f;
    const uint32_t escape_clock_div = MAX(2, (uint32_t)ceilf(byte_clock_mhz / MIPI_DSI_DEFAULT_ESCAPE_CLOCK_FREQ_MHZ));
    mipi_dsi_host_ll_set_escape_clock_division(hal->host, escape_clock_div);
    // set the timeout intervals to zero, means to disable the timeout mechanism
    mipi_dsi_host_ll_set_timeout_count(hal->host, 0, 0, 0, 0, 0, 0, 0);
    // DSI host will wait indefinitely for a read response from the DSI device
    mipi_dsi_phy_ll_set_max_read_time(hal->host, 6000);
    // set how long the DSI host will wait before sending the next transmission
    mipi_dsi_phy_ll_set_stop_wait_time(hal->host, 0x3F);

    *ret_bus = dsi_bus;
    return ESP_OK;
err:
    if (dsi_bus) {
        esp_lcd_del_dsi_bus(dsi_bus);
    }
    return ret;
}

esp_err_t esp_lcd_del_dsi_bus(esp_lcd_dsi_bus_handle_t bus)
{
    ESP_RETURN_ON_FALSE(bus, ESP_ERR_INVALID_ARG, TAG, "invalid argument");
    hbprobe_lcd_dsi_bus_t *tracked_bus = (hbprobe_lcd_dsi_bus_t *)bus;
    int bus_id = bus->bus_id;
    // Enter PHY/host shutdown while their configuration and APB clocks are
    // still available. This is also required on a partially initialized bus.
    if (bus->hal.host != NULL) {
        mipi_dsi_hal_deinit(&bus->hal);
    }
    // disable the clock source for DSI PHY
    PERIPH_RCC_ATOMIC() {
        mipi_dsi_ll_enable_phy_pllref_clock(bus_id, false);
        mipi_dsi_ll_enable_phy_config_clock(bus_id, false);
    }
    if (tracked_bus->phy_pllref_clk_src != SOC_MOD_CLK_INVALID) {
        esp_clk_tree_enable_src(tracked_bus->phy_pllref_clk_src, false);
        tracked_bus->phy_pllref_clk_src = SOC_MOD_CLK_INVALID;
    }
    if (tracked_bus->phy_cfg_clk_src != SOC_MOD_CLK_INVALID) {
        esp_clk_tree_enable_src(tracked_bus->phy_cfg_clk_src, false);
        tracked_bus->phy_cfg_clk_src = SOC_MOD_CLK_INVALID;
    }
    // disable the APB clock for accessing the DSI peripheral registers
    PERIPH_RCC_ATOMIC() {
        mipi_dsi_ll_enable_bus_clock(bus_id, false);
    }
#if CONFIG_PM_ENABLE
    if (bus->pm_lock) {
        esp_pm_lock_release(bus->pm_lock);
        esp_pm_lock_delete(bus->pm_lock);
    }
#endif
    free(bus);
    return ESP_OK;
}

#if CONFIG_LCD_ENABLE_DEBUG_LOG
__attribute__((constructor))
static void mipi_dsi_override_default_log_level(void)
{
    esp_log_level_set(TAG, ESP_LOG_VERBOSE);
}
#endif
