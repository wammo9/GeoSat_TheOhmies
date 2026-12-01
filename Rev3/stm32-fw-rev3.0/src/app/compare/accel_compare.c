/*
 * accel_compare.c - read two ADXL355s at once and show the difference.
 *
 *   EVAL  = Analog Devices EVAL-ADXL355-PMDZ, over SPI1
 *           (PMOD pin 1 CS -> D10, 2 MOSI -> D11, 3 MISO -> D12, 4 SCLK -> D13,
 *            5/11 GND, 6/12 3V3)
 *   PCB   = the Rev3-Board2-Accel PCB, over I2C1
 *           (J1 pin 6 MOSI/SDA -> D4, pin 4 SCL -> D5, pin 7 MISO/ASEL -> GND (0x1D),
 *            pin 8 3.3V -> 3V3, pin 9 GND -> GND, SW1 jumper installed)
 *
 * Both are set to +/-2 g and 125 Hz. Ten times a second the program prints one line with
 * the acceleration of each board, in m/s^2 (the average of the ~12 fresh samples in that
 * 100 ms window), plus the difference PCB - EVAL per axis. It is plain acceleration:
 * gravity is included (about 9.8 on whichever axis points up), and nothing is integrated.
 *
 * To compare fairly, put the two boards flat and still, next to each other, in the same
 * orientation (same axes up). Averaging removes most of the noise; what is left is the
 * offset difference between the two parts.
 *
 * Serial: 115200 8N1 on the ST-LINK virtual COM port.
 */
#include "adxl355.h"
#include "board.h"
#include "clock.h"
#include "debug_uart.h"
#include "i2c.h"
#include "spi.h"
#include "tick.h"
#include <math.h>
#include <stdio.h>

#define WINDOW_MS 100   /* one printed line every 100 ms (10 per second) */

typedef struct {
  float sum[3];
  int   n;
} acc_t;

static void sample(const adxl355_t *d, acc_t *a)
{
  vec3f_t v;
  bool fresh;
  if (adxl355_dev_read(d, &v, &fresh) && fresh) {
    a->sum[0] += v.x;
    a->sum[1] += v.y;
    a->sum[2] += v.z;
    a->n++;
  }
}

int main(void)
{
  clock_init();
  tick_init();
  debug_uart_init(115200);

  printf("\n=== ADXL355 comparison: EVAL board (SPI) vs Rev3 PCB (I2C) ===\n");

  i2c_init();
  spi_init();

  adxl355_t eval, pcb;
  uint8_t id_eval = 0, id_pcb = 0;
  bool eval_ok = adxl355_dev_setup(&eval, false, ADXL355_ODR_125HZ, &id_eval);
  bool pcb_ok  = adxl355_dev_setup(&pcb, true, ADXL355_ODR_125HZ, &id_pcb);

  if (eval_ok) {
    printf("[OK]   EVAL on SPI1 (PARTID 0x%02X).\n", id_eval);
  } else {
    printf("[FAIL] EVAL on SPI1 not detected (PARTID read 0x%02X, expect 0xED). "
           "Check PMOD: CS D10, MOSI D11, MISO D12, SCLK D13, 3V3, GND.\n", id_eval);
  }
  if (pcb_ok) {
    printf("[OK]   PCB on I2C1 at 0x%02X (PARTID 0x%02X).\n", pcb.addr, id_pcb);
  } else {
    printf("[FAIL] PCB on I2C not detected (PARTID read 0x%02X, expect 0xED). "
           "Check SW1 jumper, ASEL (J1 pin 7) -> GND, SDA D4 / SCL D5, 3V3, GND.\n", id_pcb);
  }
  printf("\nUnits: m/s^2, x y z per board, updated every %d ms. DIFF = PCB - EVAL.\n\n", WINDOW_MS);

  uint32_t deadline = millis() + WINDOW_MS;

  while (1) {
    acc_t ae = { { 0, 0, 0 }, 0 };
    acc_t ap = { { 0, 0, 0 }, 0 };

    while ((int32_t)(millis() - deadline) < 0) {
      if (eval_ok) { sample(&eval, &ae); }
      if (pcb_ok)  { sample(&pcb, &ap); }
      delay_ms(2);
    }
    deadline += WINDOW_MS;

    float e[3] = { 0, 0, 0 }, p[3] = { 0, 0, 0 };
    for (int i = 0; i < 3; i++) {
      if (ae.n) { e[i] = ae.sum[i] / (float)ae.n; }
      if (ap.n) { p[i] = ap.sum[i] / (float)ap.n; }
    }

    printf("t=%lu ms |", (unsigned long)millis());
    if (ae.n) {
      printf(" EVAL %8.3f %8.3f %8.3f |", (double)e[0], (double)e[1], (double)e[2]);
    } else {
      printf(" EVAL      --       --       -- |");
    }
    if (ap.n) {
      printf(" PCB %8.3f %8.3f %8.3f |", (double)p[0], (double)p[1], (double)p[2]);
    } else {
      printf(" PCB      --       --       -- |");
    }
    if (ae.n && ap.n) {
      printf(" DIFF %7.3f %7.3f %7.3f\n", (double)(p[0] - e[0]), (double)(p[1] - e[1]),
             (double)(p[2] - e[2]));
    } else {
      printf(" DIFF     --      --      --\n");
    }
  }
}
