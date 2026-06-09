#pragma once

#include <stdint.h>

#include "driver/gpio.h"
#include "esp_attr.h"
#include "hal/gpio_ll.h"
#include "soc/gpio_struct.h"
#include "cmsis_compiler.h"

#define CPU_CLOCK 360000000U
#define IO_PORT_WRITE_CYCLES 18U
#define DAP_PACKET_SIZE 512U
#define DAP_PACKET_COUNT 8U

#define DAP_DEFAULT_PORT 1U
#define DAP_DEFAULT_SWJ_CLOCK 1000000U
#define DAP_SWD 1U
#define DAP_JTAG 0U

#define SWO_UART 1U
#define SWO_UART_DRIVER 0U
#define SWO_UART_MAX_BAUDRATE 5000000U
#define SWO_MANCHESTER 0U
#define SWO_BUFFER_SIZE 32768U
#define SWO_STREAM 0U

#define DAP_UART 0U
#define DAP_UART_USB_COM_PORT 0U
#define DAP_UART_RX_BUFFER_SIZE 0U
#define DAP_UART_TX_BUFFER_SIZE 0U

#define TIMESTAMP_CLOCK 0U
#define TIMESTAMP_GET() 0U

#define DELAY_FAST_CYCLES 1U
#define DELAY_SLOW_CYCLES 7U

#define PIN_SWCLK_GPIO GPIO_NUM_48
#define PIN_SWDIO_GPIO GPIO_NUM_47
#define PIN_nRESET_GPIO GPIO_NUM_24

void hbprobe_dap_port_setup(void);
uint8_t hbprobe_dap_reset_target(void);

__STATIC_FORCEINLINE uint32_t IRAM_ATTR PIN_SWCLK_TCK_IN(void)
{
    return (uint32_t)gpio_ll_get_level(&GPIO, PIN_SWCLK_GPIO);
}

__STATIC_FORCEINLINE void IRAM_ATTR PIN_SWCLK_TCK_SET(void)
{
    gpio_ll_set_level(&GPIO, PIN_SWCLK_GPIO, 1);
}

__STATIC_FORCEINLINE void IRAM_ATTR PIN_SWCLK_TCK_CLR(void)
{
    gpio_ll_set_level(&GPIO, PIN_SWCLK_GPIO, 0);
}

__STATIC_FORCEINLINE uint32_t IRAM_ATTR PIN_SWDIO_TMS_IN(void)
{
    return (uint32_t)gpio_ll_get_level(&GPIO, PIN_SWDIO_GPIO);
}

__STATIC_FORCEINLINE void IRAM_ATTR PIN_SWDIO_TMS_SET(void)
{
    gpio_ll_set_level(&GPIO, PIN_SWDIO_GPIO, 1);
}

__STATIC_FORCEINLINE void IRAM_ATTR PIN_SWDIO_TMS_CLR(void)
{
    gpio_ll_set_level(&GPIO, PIN_SWDIO_GPIO, 0);
}

__STATIC_FORCEINLINE uint32_t IRAM_ATTR PIN_SWDIO_IN(void)
{
    return (uint32_t)gpio_ll_get_level(&GPIO, PIN_SWDIO_GPIO);
}

__STATIC_FORCEINLINE void IRAM_ATTR PIN_SWDIO_OUT(uint32_t bit)
{
    gpio_ll_set_level(&GPIO, PIN_SWDIO_GPIO, bit & 1U);
}

__STATIC_FORCEINLINE void IRAM_ATTR PIN_SWDIO_OUT_ENABLE(void)
{
    gpio_ll_output_enable(&GPIO, PIN_SWDIO_GPIO);
}

__STATIC_FORCEINLINE void IRAM_ATTR PIN_SWDIO_OUT_DISABLE(void)
{
    gpio_ll_output_disable(&GPIO, PIN_SWDIO_GPIO);
}

#define PIN_TDI_IN() 1U
#define PIN_TDI_OUT(bit) (void)(bit)
#define PIN_TDO_IN() 1U
#define PIN_nTRST_IN() 1U
#define PIN_nTRST_OUT(bit) (void)(bit)

__STATIC_FORCEINLINE uint32_t IRAM_ATTR PIN_nRESET_IN(void)
{
    return (uint32_t)gpio_ll_get_level(&GPIO, PIN_nRESET_GPIO);
}

__STATIC_FORCEINLINE void IRAM_ATTR PIN_nRESET_OUT(uint32_t bit)
{
    gpio_ll_set_level(&GPIO, PIN_nRESET_GPIO, bit & 1U);
}

#define PORT_SWD_SETUP() hbprobe_dap_port_setup()
#define PORT_JTAG_SETUP() hbprobe_dap_port_setup()
#define PORT_OFF() do { \
    gpio_set_direction(PIN_SWCLK_GPIO, GPIO_MODE_INPUT); \
    gpio_set_direction(PIN_SWDIO_GPIO, GPIO_MODE_INPUT); \
    gpio_set_level(PIN_nRESET_GPIO, 1); \
} while (0)

#define LED_CONNECTED_OUT(value) (void)(value)
#define LED_RUNNING_OUT(value) (void)(value)
#define RESET_TARGET() hbprobe_dap_reset_target()
#define DAP_SETUP() hbprobe_dap_port_setup()
