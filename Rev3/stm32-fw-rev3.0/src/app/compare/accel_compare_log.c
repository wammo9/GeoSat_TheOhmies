/*
 * accel_compare_log.c - stream every sample from both ADXL355s, for compare_accel.py.
 *
 *   EVAL = EVAL-ADXL355-PMDZ over SPI1  (CS D10, MOSI D11, MISO D12, SCLK D13)
 *   PCB  = Rev3-Board2-Accel over I2C1  (SDA D4, SCL D5, ASEL -> GND = 0x1D, SW1 jumper in)
 *
 * Both run at +/-2 g, 125 Hz. Each new sample is printed as one compact line of raw
 * 20-bit counts (256,000 counts per g):
 *     E,<ms>,<x>,<y>,<z>      EVAL board
 *     P,<ms>,<x>,<y>,<z>      PCB
 * 230400 baud (not 115200) so the printing keeps up with 2 x 125 samples/s without
 * making the program miss samples. compare_accel.py reads this and does the maths.
 *
 * For a quick human-readable comparison use accel_compare instead.
 */
#include "adxl355.h"
#include "board.h"
#include "clock.h"
#include "debug_uart.h"
#include "i2c.h"
#include "spi.h"
#include "tick.h"
#include <stdio.h>

#define LOG_BAUD 230400

int main(void)
{
  clock_init();
  tick_init();
  debug_uart_init(LOG_BAUD);

  printf("\n#START,accel_compare_log,baud=%d,odr=125\n", LOG_BAUD);

  i2c_init();
  spi_init();

  adxl355_t eval, pcb;
  uint8_t id_eval = 0, id_pcb = 0;
  bool eval_ok = adxl355_dev_setup(&eval, false, ADXL355_ODR_125HZ, &id_eval);
  bool pcb_ok  = adxl355_dev_setup(&pcb, true, ADXL355_ODR_125HZ, &id_pcb);

  printf(eval_ok ? "#OK,EVAL,SPI1,partid=0x%02X\n" : "#FAIL,EVAL,partid=0x%02X\n", id_eval);
  if (pcb_ok) {
    printf("#OK,PCB,I2C1,addr=0x%02X,partid=0x%02X\n", pcb.addr, id_pcb);
  } else {
    printf("#FAIL,PCB,partid=0x%02X\n", id_pcb);
  }

  while (1) {
    int32_t c[3];
    bool fresh;

    if (eval_ok && adxl355_dev_read_raw(&eval, c, &fresh) && fresh) {
      printf("E,%lu,%ld,%ld,%ld\n", (unsigned long)millis(), (long)c[0], (long)c[1], (long)c[2]);
    }
    if (pcb_ok && adxl355_dev_read_raw(&pcb, c, &fresh) && fresh) {
      printf("P,%lu,%ld,%ld,%ld\n", (unsigned long)millis(), (long)c[0], (long)c[1], (long)c[2]);
    }
  }
}
