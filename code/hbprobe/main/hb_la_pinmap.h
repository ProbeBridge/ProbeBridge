#pragma once

#include <stdint.h>

#include "driver/gpio.h"
#include "hb_la_internal.h"

#if HB_LA_PINMAP_WINDOWS
#define HB_LA_RX_PINMAP_NAME "windows"
#define HB_LA_RX_DATA_GPIOS_INIT { \
    GPIO_NUM_2, GPIO_NUM_3, GPIO_NUM_4, GPIO_NUM_5, \
    GPIO_NUM_6, GPIO_NUM_20, GPIO_NUM_21, GPIO_NUM_22, \
    GPIO_NUM_23, GPIO_NUM_26, GPIO_NUM_27, GPIO_NUM_32, \
    GPIO_NUM_33, GPIO_NUM_36, GPIO_NUM_48, GPIO_NUM_46, \
}
#define HB_LA_RX_CLK_IN_GPIO GPIO_NUM_47
#define HB_LA_RX_CLK_OUT_GPIO GPIO_NUM_NC
#else
#define HB_LA_RX_PINMAP_NAME "macos"
#define HB_LA_RX_DATA_GPIOS_INIT { \
    GPIO_NUM_39, GPIO_NUM_40, GPIO_NUM_41, GPIO_NUM_42, \
    GPIO_NUM_43, GPIO_NUM_44, GPIO_NUM_45, GPIO_NUM_46, \
    GPIO_NUM_47, GPIO_NUM_48, GPIO_NUM_49, GPIO_NUM_50, \
    GPIO_NUM_52, GPIO_NUM_53, GPIO_NUM_54, GPIO_NUM_11, \
}
#define HB_LA_RX_CLK_IN_GPIO GPIO_NUM_16
#define HB_LA_RX_CLK_OUT_GPIO GPIO_NUM_23
#endif

static inline gpio_num_t hb_la_rx_data_gpio(uint32_t index)
{
    static const gpio_num_t gpios[HB_LA_CHANNEL_COUNT] = HB_LA_RX_DATA_GPIOS_INIT;
    return index < HB_LA_CHANNEL_COUNT ? gpios[index] : GPIO_NUM_NC;
}

static inline void hb_la_prepare_rx_pins(uint32_t data_width, gpio_num_t clk_gpio)
{
    if (data_width > HB_LA_CHANNEL_COUNT) {
        data_width = HB_LA_CHANNEL_COUNT;
    }
    for (uint32_t i = 0; i < data_width; i++) {
        gpio_num_t gpio = hb_la_rx_data_gpio(i);
        if (gpio == GPIO_NUM_NC) {
            continue;
        }
        gpio_reset_pin(gpio);
        gpio_set_pull_mode(gpio, GPIO_FLOATING);
        gpio_output_disable(gpio);
        gpio_input_enable(gpio);
        gpio_set_direction(gpio, GPIO_MODE_INPUT);
    }
    if (clk_gpio != GPIO_NUM_NC) {
        gpio_reset_pin(clk_gpio);
        gpio_set_pull_mode(clk_gpio, GPIO_FLOATING);
        gpio_output_disable(clk_gpio);
        gpio_input_enable(clk_gpio);
        gpio_set_direction(clk_gpio, GPIO_MODE_INPUT);
    }
}