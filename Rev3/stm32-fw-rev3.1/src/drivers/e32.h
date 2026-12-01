/*
 * e32.h - Ebyte E32 UART LoRa module (Rev 3.1).
 *
 * The E32 is a complete radio: an SX127x LoRa chip plus its own MCU. The STM32
 * only talks UART to it. In "normal" mode (M0 = M1 = 0) every byte written to
 * its RXD pin is sent over the air as-is (transparent mode); bytes it receives
 * over the air come out of its TXD pin. Radio settings (channel, air data
 * rate, address, power) live inside the module and are set in "sleep/config"
 * mode (M0 = M1 = 1), which this driver only reads, never writes.
 *
 * AUX is the module's busy line: LOW while it is taking in UART data or still
 * transmitting it, HIGH when idle. The driver waits for AUX HIGH before
 * sending and after every mode change (plus 2 ms, per the E32 manual).
 *
 * Same job the Arduino LoRa_E32 library did in transparent mode:
 *   e32ttl.begin()          -> e32_init()
 *   e32ttl.sendMessage(msg) -> e32_send_str(msg)
 */
#ifndef E32_H
#define E32_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* One over-the-air packet in transparent mode. Longer writes are split by the
 * module into several packets, which a receiver may print as separate pieces. */
#define E32_MAX_PACKET 58U

typedef enum {
  E32_OK = 0,             /* handed to the module (like rs.code == 1 on Arduino) */
  E32_ERR_EMPTY,          /* nothing to send */
  E32_ERR_TOO_LONG,       /* > E32_MAX_PACKET bytes */
  E32_ERR_BUSY,           /* AUX stayed LOW: module still busy, or not powered */
  E32_ERR_NOT_AVAILABLE   /* built with the GPS on USART1 (GPS_LINK_I2C = 0) */
} e32_status_t;

/* The module's 6-byte parameter block (E32 manual, "Parameter setting"). */
typedef struct {
  uint8_t head;    /* 0xC0 = saved settings, 0xC2 = temporary */
  uint8_t addh;    /* module address, high byte */
  uint8_t addl;    /* module address, low byte */
  uint8_t sped;    /* [7:6] UART parity, [5:3] UART baud, [2:0] air data rate */
  uint8_t chan;    /* channel: MHz = base + chan (base depends on the model) */
  uint8_t option;  /* [7] fixed/transparent, [1:0] TX power, ... */
} e32_config_t;

/* UART + pins, module put in normal mode. Returns true if the module answered:
 * with M0/M1 wired, a valid config read-back; without, AUX going HIGH (or just
 * true when AUX isn't wired either). */
bool e32_init(void);

/* Read the module's settings (sleep mode, C1 C1 C1). Needs E32_HAS_MODE_PINS. */
bool e32_read_config(e32_config_t *cfg);

/* Human-readable one-liner of a config block, e.g.
 * "addr 0x0000 ch 0x0F uart 9600 8N1 air 2.4k transparent pwr max". */
void e32_format_config(const e32_config_t *cfg, char *buf, size_t size);

/* Send bytes / a C string. Waits up to 1 s for the module to be idle, then
 * writes the bytes (~1 ms per byte at 9600 baud) and returns. The module
 * transmits in the background; AUX stays LOW until it's done. */
e32_status_t e32_send(const uint8_t *data, size_t len);
e32_status_t e32_send_str(const char *s);

bool e32_busy(void);                        /* AUX LOW */
bool e32_wait_idle(uint32_t timeout_ms);    /* true once AUX is HIGH */

/* Bytes received over the air (interrupt-driven ring buffer). -1 if none. */
int      e32_getc(void);
uint32_t e32_rx_overflows(void);

const char *e32_status_str(e32_status_t st);

#endif /* E32_H */
