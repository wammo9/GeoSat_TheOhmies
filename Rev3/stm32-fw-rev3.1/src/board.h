/*
 * board.h - NUCLEO-L432KC pin map for the GeoSat sensor module (Rev 3.1).
 *
 *  Function         MCU pin   Nucleo-32 header   Was on XIAO ESP32-C6
 *  ---------------  -------   ----------------   --------------------
 *  User LED (LD3)   PB3       D13                -   (shared with SPI1 SCK: unused by
 *                                                      geosat_fw / geosat_hil since 2.4)
 *  SPI1 SCK         PB3       D13                -   ADXL355 PMOD pin 4
 *  SPI1 MISO        PB4       D12                -   ADXL355 PMOD pin 3
 *  SPI1 MOSI        PB5       D11                -   ADXL355 PMOD pin 2
 *  ADXL355 CS       PA11      D10                -   ADXL355 PMOD pin 1
 *  ADXL355 DRDY     PA8       D9  (optional)     -   ADXL355 PMOD pin 10
 *  Debug UART TX    PA2       (ST-LINK VCP)      USB CDC Serial
 *  Debug UART RX    PA15      (ST-LINK VCP)      USB CDC Serial
 *  I2C1 SDA         PB7       D4                 D4 / GPIO22
 *  I2C1 SCL         PB6       D5                 D5 / GPIO23
 *  SAM-M10Q GPS     PB7/PB6   D4/D5 (I2C1, 0x42) -  (default, GPS_LINK_I2C = 1)
 *    or, UART mode: PA9 D1 -> RXD, PA10 D0 <- TXD   (GPS_LINK_I2C = 0, no LoRa then)
 *  E32 LoRa RXD     PA9       D1  (USART1 TX)    Rev 3.1: Ebyte E32 UART LoRa module
 *  E32 LoRa TXD     PA10      D0  (USART1 RX)
 *  E32 M0           PA0       A0  (mode select; or tie to GND)
 *  E32 M1           PA1       A1  (mode select; or tie to GND)
 *  E32 AUX          PA3       A2  (high = module idle)
 *  (RM3100 magnetometer is on the I2C1 bus too, address 0x20; tie its I2CEN
 *   pin to 3V3 to select I2C.)
 *  ADXL355 (Rev 3.1 custom breakout) is on I2C1 too, address 0x1D (ASEL low) or 0x53.
 *  (TMP117 temperature sensor is on the I2C1 bus above, address 0x48.
 *   PA0 / A0 is now free; the old TMP36 analog input is gone.)
 *
 *  !! Nucleo-32 gotcha: solder bridges SB16/SB18 tie PB6/PB7 to PA6/PA5
 *     (A5/A4) by default. Leave A4/A5 unconnected (or remove the bridges).
 *
 *  NOTE: the GPS moved from D2 to D0. USART1 RX is on PA10 (D0), not D2.
 *
 *  GPS = u-blox SAM-M10Q (Rev 2.1), read over I2C on the shared sensor bus.
 *  On the flight board it gets its own I2C bus; only SENS_I2C/pins change.
 */
#ifndef BOARD_H
#define BOARD_H

#include "stm32l4xx.h"
#include "stm32l4xx_ll_bus.h"
#include "stm32l4xx_ll_gpio.h"

/* User LED */
#define LED_PORT        GPIOB
#define LED_PIN         LL_GPIO_PIN_3
#define LED_GPIO_CLK()  LL_AHB2_GRP1_EnableClock(LL_AHB2_GRP1_PERIPH_GPIOB)

/* Debug UART (USART2 -> ST-LINK virtual COM port) */
#define DBG_UART        USART2
#define DBG_TX_PORT     GPIOA
#define DBG_TX_PIN      LL_GPIO_PIN_2
#define DBG_TX_AF       LL_GPIO_AF_7
#define DBG_RX_PORT     GPIOA
#define DBG_RX_PIN      LL_GPIO_PIN_15
#define DBG_RX_AF       LL_GPIO_AF_3

/* I2C1 sensor bus */
#define SENS_I2C        I2C1
#define I2C_SCL_PORT    GPIOB
#define I2C_SCL_PIN     LL_GPIO_PIN_6
#define I2C_SDA_PORT    GPIOB
#define I2C_SDA_PIN     LL_GPIO_PIN_7
#define I2C_AF          LL_GPIO_AF_4

/* SPI1 -> ADXL355 (EVAL-ADXL355-PMDZ). PB3 is also the Nucleo's LD3 LED, so the
 * LED flickers with SCK; the firmware images that use SPI don't drive the LED. */
#define SENS_SPI        SPI1
#define SPI_SCK_PORT    GPIOB
#define SPI_SCK_PIN     LL_GPIO_PIN_3
#define SPI_MISO_PORT   GPIOB
#define SPI_MISO_PIN    LL_GPIO_PIN_4
#define SPI_MOSI_PORT   GPIOB
#define SPI_MOSI_PIN    LL_GPIO_PIN_5
#define SPI_AF          LL_GPIO_AF_5
#define SPI_CS_PORT     GPIOA
#define SPI_CS_PIN      LL_GPIO_PIN_11
/* ADXL355 bus: 1 = I2C1 (custom breakout, Rev 3.1 default), 0 = SPI1 above (PMOD eval board).
 * I2C wiring: CS/SCL (pin 1) -> SCL D5, MOSI/SDA (pin 3) -> SDA D4, SCLK/VSSIO (pin 2) -> GND
 * (selects I2C), MISO/ASEL (pin 4) -> GND for 0x1D or 3V3 for 0x53. Both addresses are probed. */
#ifndef ADXL355_BUS_I2C
#define ADXL355_BUS_I2C 1
#endif
#define ADXL355_I2C_ADDR_A 0x1DU   /* ASEL = GND */
#define ADXL355_I2C_ADDR_B 0x53U   /* ASEL = VDDIO */
#define ADXL_DRDY_PORT  GPIOA
#define ADXL_DRDY_PIN   LL_GPIO_PIN_8

/* GPS UART (USART1) - used only when GPS_LINK_I2C = 0 */
#define GPS_UART        USART1
#define GPS_UART_IRQn   USART1_IRQn
#define GPS_TX_PORT     GPIOA
#define GPS_TX_PIN      LL_GPIO_PIN_9
#define GPS_RX_PORT     GPIOA
#define GPS_RX_PIN      LL_GPIO_PIN_10
#define GPS_AF          LL_GPIO_AF_7
#define GPS_BAUD        9600U   /* SAM-M10Q factory default (CFG-UART1-BAUDRATE) */

/* GPS transport: 1 = I2C (DDC) on the sensor bus, 0 = USART1 above.
 * Set from CMake: -DGPS_LINK_I2C=OFF switches to UART. */
#ifndef GPS_LINK_I2C
#define GPS_LINK_I2C    1
#endif
#define GPS_I2C_ADDR    0x42U   /* u-blox default */

/* Ebyte E32 LoRa module (Rev 3.1) on USART1. Needs GPS_LINK_I2C = 1 (USART1 free).
 * E32 I/O is 3.3 V logic, so it connects straight to the STM32 (no level shifter;
 * the Arduino Uno needed one because it runs at 5 V). */
#define E32_UART        USART1
#define E32_UART_IRQn   USART1_IRQn
#define E32_TX_PORT     GPIOA          /* STM32 TX -> E32 RXD */
#define E32_TX_PIN      LL_GPIO_PIN_9
#define E32_RX_PORT     GPIOA          /* STM32 RX <- E32 TXD */
#define E32_RX_PIN      LL_GPIO_PIN_10
#define E32_AF          LL_GPIO_AF_7
#define E32_BAUD        9600U          /* E32 factory default UART rate */
#define E32_M0_PORT     GPIOA
#define E32_M0_PIN      LL_GPIO_PIN_0
#define E32_M1_PORT     GPIOA
#define E32_M1_PIN      LL_GPIO_PIN_1
#define E32_AUX_PORT    GPIOA
#define E32_AUX_PIN     LL_GPIO_PIN_3
/* Set to 0 if M0/M1 are tied to GND instead of wired to A0/A1 (normal mode only,
 * no config read-back), or if AUX isn't wired (fixed delays instead). */
#ifndef E32_HAS_MODE_PINS
#define E32_HAS_MODE_PINS 1
#endif
#ifndef E32_HAS_AUX
#define E32_HAS_AUX       1
#endif

/* I2C addresses (7-bit) */
#define TMP117_ADDR     0x48U   /* Adafruit 4821 default (ADD0 -> GND) */
#define LSM6DSOX_ADDR   0x6AU
#define LIS3MDL_ADDR_A  0x1EU   /* address the ESP32 code used */
#define LIS3MDL_ADDR_B  0x1CU   /* Adafruit breakout default */
#define INA219_ADDR     0x40U
#define RM3100_ADDR     0x20U   /* PNI breakout, SA0 = SA1 = GND (0x21-0x23 also probed) */

/* Put a pin in alternate-function mode (picks AFRL/AFRH for you). */
static inline void gpio_af(GPIO_TypeDef *port, uint32_t pin, uint32_t af,
                           uint32_t otype, uint32_t pull)
{
  LL_GPIO_SetPinMode(port, pin, LL_GPIO_MODE_ALTERNATE);
  LL_GPIO_SetPinOutputType(port, pin, otype);
  LL_GPIO_SetPinSpeed(port, pin, LL_GPIO_SPEED_FREQ_HIGH);
  LL_GPIO_SetPinPull(port, pin, pull);
  if (pin <= LL_GPIO_PIN_7) {
    LL_GPIO_SetAFPin_0_7(port, pin, af);
  } else {
    LL_GPIO_SetAFPin_8_15(port, pin, af);
  }
}

static inline void board_led_init(void)
{
  LED_GPIO_CLK();
  LL_GPIO_SetPinMode(LED_PORT, LED_PIN, LL_GPIO_MODE_OUTPUT);
  LL_GPIO_SetPinOutputType(LED_PORT, LED_PIN, LL_GPIO_OUTPUT_PUSHPULL);
  LL_GPIO_SetPinSpeed(LED_PORT, LED_PIN, LL_GPIO_SPEED_FREQ_LOW);
  LL_GPIO_SetPinPull(LED_PORT, LED_PIN, LL_GPIO_PULL_NO);
  LL_GPIO_ResetOutputPin(LED_PORT, LED_PIN);
}

static inline void board_led_toggle(void) { LL_GPIO_TogglePin(LED_PORT, LED_PIN); }

#endif /* BOARD_H */
