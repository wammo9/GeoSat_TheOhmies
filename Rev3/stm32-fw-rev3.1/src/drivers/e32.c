/*
 * e32.c - Ebyte E32 UART LoRa module on USART1 (see e32.h).
 */
#include "e32.h"
#include "board.h"
#include "tick.h"
#include <stdio.h>
#include <string.h>

const char *e32_status_str(e32_status_t st)
{
  switch (st) {
    case E32_OK:                return "ok";
    case E32_ERR_EMPTY:         return "empty message";
    case E32_ERR_TOO_LONG:      return "longer than 58 bytes";
    case E32_ERR_BUSY:          return "module busy (AUX low) - powered? wired?";
    case E32_ERR_NOT_AVAILABLE: return "not built in (GPS is using USART1)";
    default:                    return "?";
  }
}

void e32_format_config(const e32_config_t *c, char *buf, size_t size)
{
  static const char *const baud[8] = { "1200", "2400", "4800", "9600",
                                       "19200", "38400", "57600", "115200" };
  static const char *const air[8]  = { "0.3k", "1.2k", "2.4k", "4.8k",
                                       "9.6k", "19.2k", "19.2k", "19.2k" };
  static const char *const par[4]  = { "8N1", "8O1", "8E1", "8N1" };
  static const char *const pwr[4]  = { "max", "max-3dB", "max-6dB", "max-10dB" };
  snprintf(buf, size, "addr 0x%02X%02X ch 0x%02X uart %s %s air %s %s pwr %s",
           c->addh, c->addl, c->chan,
           baud[(c->sped >> 3) & 7U], par[(c->sped >> 6) & 3U], air[c->sped & 7U],
           (c->option & 0x80U) ? "fixed" : "transparent", pwr[c->option & 3U]);
}

#if GPS_LINK_I2C   /* ------------------------------------------------------------ */

#include "stm32l4xx_ll_rcc.h"
#include "stm32l4xx_ll_usart.h"

#define RX_BUF_SIZE     256U    /* power of two */
#define IDLE_TIMEOUT_MS 1000U   /* wait for AUX before a send / after a mode change */
#define AUX_SETTLE_MS   2U      /* E32 manual: wait 2 ms after AUX goes HIGH */
#define NO_AUX_DELAY_MS 100U    /* without AUX: fixed wait after a mode change */

static volatile uint8_t  s_rx[RX_BUF_SIZE];
static volatile uint16_t s_head;    /* written by the ISR */
static volatile uint16_t s_tail;    /* written by main */
static volatile uint32_t s_ovf;

/* ---- pins ------------------------------------------------------------------ */

static void gpio_out(GPIO_TypeDef *port, uint32_t pin)
{
  LL_GPIO_SetPinMode(port, pin, LL_GPIO_MODE_OUTPUT);
  LL_GPIO_SetPinOutputType(port, pin, LL_GPIO_OUTPUT_PUSHPULL);
  LL_GPIO_SetPinSpeed(port, pin, LL_GPIO_SPEED_FREQ_LOW);
  LL_GPIO_SetPinPull(port, pin, LL_GPIO_PULL_NO);
}

bool e32_busy(void)
{
#if E32_HAS_AUX
  return !LL_GPIO_IsInputPinSet(E32_AUX_PORT, E32_AUX_PIN);
#else
  return false;
#endif
}

bool e32_wait_idle(uint32_t timeout_ms)
{
#if E32_HAS_AUX
  uint32_t t0 = millis();
  while (e32_busy()) {
    if ((millis() - t0) > timeout_ms) {
      return false;
    }
  }
  delay_ms(AUX_SETTLE_MS);
#else
  (void)timeout_ms;
#endif
  return true;
}

#if E32_HAS_MODE_PINS
/* mode 0 = normal (M0 = M1 = 0), mode 3 = sleep/config (M0 = M1 = 1) */
static bool set_mode(bool config)
{
  if (config) {
    LL_GPIO_SetOutputPin(E32_M0_PORT, E32_M0_PIN);
    LL_GPIO_SetOutputPin(E32_M1_PORT, E32_M1_PIN);
  } else {
    LL_GPIO_ResetOutputPin(E32_M0_PORT, E32_M0_PIN);
    LL_GPIO_ResetOutputPin(E32_M1_PORT, E32_M1_PIN);
  }
#if E32_HAS_AUX
  delay_ms(10);                       /* AUX drops shortly after the mode pins change */
  return e32_wait_idle(IDLE_TIMEOUT_MS);
#else
  delay_ms(NO_AUX_DELAY_MS);
  return true;
#endif
}
#endif

/* ---- UART ------------------------------------------------------------------ */

static void uart_write(const uint8_t *buf, size_t len)
{
  for (size_t i = 0; i < len; i++) {
    while (!LL_USART_IsActiveFlag_TXE(E32_UART)) { }
    LL_USART_TransmitData8(E32_UART, buf[i]);
  }
  while (!LL_USART_IsActiveFlag_TC(E32_UART)) { }   /* last bit fully out */
}

void USART1_IRQHandler(void)
{
  /* Errors must be cleared or the interrupt keeps firing */
  if (LL_USART_IsActiveFlag_ORE(E32_UART)) { LL_USART_ClearFlag_ORE(E32_UART); s_ovf++; }
  if (LL_USART_IsActiveFlag_FE(E32_UART))  { LL_USART_ClearFlag_FE(E32_UART); }
  if (LL_USART_IsActiveFlag_NE(E32_UART))  { LL_USART_ClearFlag_NE(E32_UART); }

  if (LL_USART_IsActiveFlag_RXNE(E32_UART)) {
    uint8_t  c    = LL_USART_ReceiveData8(E32_UART);
    uint16_t next = (uint16_t)((s_head + 1U) & (RX_BUF_SIZE - 1U));
    if (next != s_tail) {
      s_rx[s_head] = c;
      s_head = next;
    } else {
      s_ovf++;
    }
  }
}

int e32_getc(void)
{
  if (s_tail == s_head) {
    return -1;
  }
  uint8_t c = s_rx[s_tail];
  s_tail = (uint16_t)((s_tail + 1U) & (RX_BUF_SIZE - 1U));
  return c;
}

uint32_t e32_rx_overflows(void) { return s_ovf; }

static void rx_flush(void)
{
  NVIC_DisableIRQ(E32_UART_IRQn);
  s_tail = s_head;
  NVIC_EnableIRQ(E32_UART_IRQn);
}

/* ---- public ---------------------------------------------------------------- */

bool e32_read_config(e32_config_t *cfg)
{
#if E32_HAS_MODE_PINS
  if (!set_mode(true)) {
    (void)set_mode(false);
    return false;
  }
  rx_flush();
  static const uint8_t cmd[3] = { 0xC1, 0xC1, 0xC1 };   /* "read parameters" */
  uart_write(cmd, sizeof cmd);

  uint8_t  r[6];
  uint8_t  n  = 0;
  uint32_t t0 = millis();
  while (n < sizeof r && (millis() - t0) < 200U) {
    int c = e32_getc();
    if (c >= 0) {
      r[n++] = (uint8_t)c;
    }
  }
  bool ok = set_mode(false);
  if (n < sizeof r || (r[0] != 0xC0 && r[0] != 0xC2)) {
    return false;
  }
  cfg->head = r[0]; cfg->addh = r[1]; cfg->addl = r[2];
  cfg->sped = r[3]; cfg->chan = r[4]; cfg->option = r[5];
  return ok;
#else
  (void)cfg;
  return false;
#endif
}

bool e32_init(void)
{
  LL_AHB2_GRP1_EnableClock(LL_AHB2_GRP1_PERIPH_GPIOA);
  LL_APB2_GRP1_EnableClock(LL_APB2_GRP1_PERIPH_USART1);
  LL_RCC_SetUSARTClockSource(LL_RCC_USART1_CLKSOURCE_PCLK2);

#if E32_HAS_MODE_PINS
  gpio_out(E32_M0_PORT, E32_M0_PIN);
  gpio_out(E32_M1_PORT, E32_M1_PIN);
  LL_GPIO_ResetOutputPin(E32_M0_PORT, E32_M0_PIN);     /* normal mode */
  LL_GPIO_ResetOutputPin(E32_M1_PORT, E32_M1_PIN);
#endif
#if E32_HAS_AUX
  LL_GPIO_SetPinMode(E32_AUX_PORT, E32_AUX_PIN, LL_GPIO_MODE_INPUT);
  LL_GPIO_SetPinPull(E32_AUX_PORT, E32_AUX_PIN, LL_GPIO_PULL_NO);
#endif

  gpio_af(E32_TX_PORT, E32_TX_PIN, E32_AF, LL_GPIO_OUTPUT_PUSHPULL, LL_GPIO_PULL_NO);
  gpio_af(E32_RX_PORT, E32_RX_PIN, E32_AF, LL_GPIO_OUTPUT_PUSHPULL, LL_GPIO_PULL_UP);

  LL_USART_Disable(E32_UART);
  LL_USART_ConfigCharacter(E32_UART, LL_USART_DATAWIDTH_8B, LL_USART_PARITY_NONE,
                           LL_USART_STOPBITS_1);
  LL_USART_SetTransferDirection(E32_UART, LL_USART_DIRECTION_TX_RX);
  LL_USART_SetOverSampling(E32_UART, LL_USART_OVERSAMPLING_16);
  /* PCLK2 == SystemCoreClock (APB2 prescaler /1, see clock.c) */
  LL_USART_SetBaudRate(E32_UART, SystemCoreClock, LL_USART_OVERSAMPLING_16, E32_BAUD);
  LL_USART_Enable(E32_UART);
  while (!LL_USART_IsActiveFlag_TEACK(E32_UART) || !LL_USART_IsActiveFlag_REACK(E32_UART)) { }

  LL_USART_EnableIT_RXNE(E32_UART);   /* also fires on overrun */
  NVIC_SetPriority(E32_UART_IRQn, 5);
  NVIC_EnableIRQ(E32_UART_IRQn);

  delay_ms(50);   /* module boot after power-up */
#if E32_HAS_MODE_PINS
  e32_config_t cfg;
  return e32_read_config(&cfg);
#else
  return e32_wait_idle(IDLE_TIMEOUT_MS);
#endif
}

e32_status_t e32_send(const uint8_t *data, size_t len)
{
  if (len == 0U) {
    return E32_ERR_EMPTY;
  }
  if (len > E32_MAX_PACKET) {
    return E32_ERR_TOO_LONG;
  }
  if (!e32_wait_idle(IDLE_TIMEOUT_MS)) {
    return E32_ERR_BUSY;
  }
  uart_write(data, len);
  return E32_OK;
}

#else  /* GPS on USART1: no LoRa in this build ------------------------------------ */

bool         e32_init(void)                          { return false; }
bool         e32_read_config(e32_config_t *cfg)      { (void)cfg; return false; }
e32_status_t e32_send(const uint8_t *d, size_t n)    { (void)d; (void)n; return E32_ERR_NOT_AVAILABLE; }
bool         e32_busy(void)                          { return false; }
bool         e32_wait_idle(uint32_t t)               { (void)t; return true; }
int          e32_getc(void)                          { return -1; }
uint32_t     e32_rx_overflows(void)                  { return 0; }

#endif

e32_status_t e32_send_str(const char *s)
{
  return e32_send((const uint8_t *)s, strlen(s));
}
