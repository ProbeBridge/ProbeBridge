#pragma once

#include <stdint.h>

#include "driver/gpio.h"
#include "esp_attr.h"
#include "hal/gpio_ll.h"
#include "soc/gpio_struct.h"
#include "cmsis_compiler.h"
#include "hbprobe_dedicated_io.h"

#define CPU_CLOCK 360000000U
#define IO_PORT_WRITE_CYCLES 18U
#define HBPROBE_SWCLK_HALF_OVERHEAD_CYCLES 80U
#define HBPROBE_SWCLK_LOOP_CYCLES 3U
#define DAP_PACKET_SIZE 2048U
#define DAP_PACKET_COUNT 8U

#define DAP_DEFAULT_PORT 1U
#define DAP_DEFAULT_SWJ_CLOCK 10000000U
#define DAP_SWD 1U
#define DAP_JTAG 1U
#define DAP_JTAG_DEV_CNT 8U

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

#define PIN_SWCLK_GPIO GPIO_NUM_42
#define PIN_SWDIO_GPIO GPIO_NUM_43
#define PIN_nRESET_GPIO GPIO_NUM_6
#define PIN_SWD_MARKER_GPIO GPIO_NUM_32
#define PIN_SWD_STAGE_GPIO GPIO_NUM_33
#define PIN_JTAG_TCK_GPIO PIN_SWCLK_GPIO
#define PIN_JTAG_TDI_GPIO GPIO_NUM_41
#define PIN_JTAG_TDO_GPIO GPIO_NUM_40
#define PIN_JTAG_TMS_GPIO PIN_SWDIO_GPIO
#define PIN_SWCLK_MASK hbprobe_gpio_low_mask(PIN_SWCLK_GPIO)
#define PIN_SWDIO_MASK hbprobe_gpio_low_mask(PIN_SWDIO_GPIO)
#define PIN_nRESET_MASK hbprobe_gpio_low_mask(PIN_nRESET_GPIO)
#define PIN_JTAG_TCK_MASK hbprobe_gpio_low_mask(PIN_JTAG_TCK_GPIO)
#define PIN_JTAG_TDI_MASK hbprobe_gpio_low_mask(PIN_JTAG_TDI_GPIO)
#define PIN_JTAG_TDO_MASK hbprobe_gpio_low_mask(PIN_JTAG_TDO_GPIO)
#define PIN_JTAG_TMS_MASK hbprobe_gpio_low_mask(PIN_JTAG_TMS_GPIO)
#define PIN_SWD_MARKER_MASK (1UL << (PIN_SWD_MARKER_GPIO - 32))
#define PIN_SWD_STAGE_MASK (1UL << (PIN_SWD_STAGE_GPIO - 32))

void hbprobe_dap_port_setup(void);
void hbprobe_dap_swd_connect_setup(void);
void hbprobe_dap_jtag_connect_setup(void);
void hbprobe_dap_port_off(void);
uint8_t hbprobe_dap_reset_target(void);

__STATIC_FORCEINLINE uint32_t hbprobe_gpio_low_mask(gpio_num_t gpio)
{
    const uint32_t index = (uint32_t)gpio;
    return index < 32U ? (1UL << index) : 0U;
}

__STATIC_FORCEINLINE uint32_t IRAM_ATTR PIN_SWCLK_TCK_IN(void)
{
    return (hbprobe_dedicated_read_in() & HBPROBE_DEDIC_SWCLK_MASK) ? 1U : 0U;
}

__STATIC_FORCEINLINE void IRAM_ATTR PIN_SWCLK_TCK_SET(void)
{
    hbprobe_dedicated_swclk_set();
}

__STATIC_FORCEINLINE void IRAM_ATTR PIN_SWCLK_TCK_CLR(void)
{
    hbprobe_dedicated_swclk_clr();
}

__STATIC_FORCEINLINE uint32_t IRAM_ATTR PIN_SWDIO_TMS_IN(void)
{
    return hbprobe_dedicated_swdio_in();
}

__STATIC_FORCEINLINE void IRAM_ATTR PIN_SWDIO_TMS_SET(void)
{
    hbprobe_dedicated_swdio_set();
}

__STATIC_FORCEINLINE void IRAM_ATTR PIN_SWDIO_TMS_CLR(void)
{
    hbprobe_dedicated_swdio_clr();
}

__STATIC_FORCEINLINE uint32_t IRAM_ATTR PIN_SWDIO_IN(void)
{
    return hbprobe_dedicated_swdio_in();
}

__STATIC_FORCEINLINE void IRAM_ATTR PIN_SWDIO_OUT(uint32_t bit)
{
    if (bit & 1U) {
        hbprobe_dedicated_swdio_set();
    } else {
        hbprobe_dedicated_swdio_clr();
    }
}

__STATIC_FORCEINLINE void IRAM_ATTR PIN_SWDIO_OUT_ENABLE(void)
{
    hbprobe_dedicated_output_enable(HBPROBE_DEDIC_SWDIO_MASK);
}

__STATIC_FORCEINLINE void IRAM_ATTR PIN_SWDIO_OUT_DISABLE(void)
{
    hbprobe_dedicated_output_disable(HBPROBE_DEDIC_SWDIO_MASK);
}

__STATIC_FORCEINLINE void IRAM_ATTR HBPROBE_SWD_MARKER_SET(void)
{
    GPIO.out1_w1ts.val = PIN_SWD_MARKER_MASK;
}

__STATIC_FORCEINLINE void IRAM_ATTR HBPROBE_SWD_MARKER_CLR(void)
{
    GPIO.out1_w1tc.val = PIN_SWD_MARKER_MASK;
}

__STATIC_FORCEINLINE void IRAM_ATTR HBPROBE_SWD_STAGE_SET(void)
{
    GPIO.out1_w1ts.val = PIN_SWD_STAGE_MASK;
}

__STATIC_FORCEINLINE void IRAM_ATTR HBPROBE_SWD_STAGE_CLR(void)
{
    GPIO.out1_w1tc.val = PIN_SWD_STAGE_MASK;
}

__STATIC_FORCEINLINE uint32_t IRAM_ATTR PIN_TDI_IN(void)
{
    return hbprobe_dedicated_jtag_tdi_in();
}

__STATIC_FORCEINLINE void IRAM_ATTR PIN_TDI_OUT(uint32_t bit)
{
    if (bit & 1U) {
        hbprobe_dedicated_jtag_tdi_set();
    } else {
        hbprobe_dedicated_jtag_tdi_clr();
    }
}

__STATIC_FORCEINLINE uint32_t IRAM_ATTR PIN_TDO_IN(void)
{
    return hbprobe_dedicated_jtag_tdo_in();
}

#define PIN_nTRST_IN() 1U
#define PIN_nTRST_OUT(bit) (void)(bit)

__STATIC_FORCEINLINE uint32_t IRAM_ATTR PIN_nRESET_IN(void)
{
    /*
     * nRESET is not a SWD data hot-path signal.  Read the pad through the
     * GPIO input register even when SWCLK/SWDIO are routed through dedicated
     * GPIO; on ESP32-P4 the dedicated input CSR did not reliably mirror the
     * GPIO6 reset pad while the normal GPIO read did.
     */
    return (GPIO.in.val & PIN_nRESET_MASK) ? 1U : 0U;
}

__STATIC_FORCEINLINE void IRAM_ATTR PIN_nRESET_OUT(uint32_t bit)
{
    if (bit & 1U) {
        GPIO.out_w1ts.val = PIN_nRESET_MASK;
    } else {
        GPIO.out_w1tc.val = PIN_nRESET_MASK;
    }
}

#define PORT_SWD_SETUP() hbprobe_dap_swd_connect_setup()
#define PORT_JTAG_SETUP() hbprobe_dap_jtag_connect_setup()
#define PORT_OFF() hbprobe_dap_port_off()

#define LED_CONNECTED_OUT(value) (void)(value)
#define LED_RUNNING_OUT(value) (void)(value)
#define RESET_TARGET() hbprobe_dap_reset_target()
#define DAP_SETUP() hbprobe_dap_port_setup()
