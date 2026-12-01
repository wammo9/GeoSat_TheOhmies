/*
 * power_rm3100.c - measure the current the RM3100 magnetometer draws, using an INA219.
 *
 * Same method as power_tmp117.c: the RM3100 is started the way geosat_fw does
 * (continuous mode, cycle count 200, 37 Hz), then the INA219 shunt reading is
 * averaged over each 500 ms window and printed with the bus voltage, power and
 * the RM3100's total field |B| so you can see it is alive. Nothing else on the
 * board is initialised.
 *
 * Wiring (high-side measurement, INA219 in series with the RM3100 supply):
 *   external 3.3 V (+) -> INA219 VIN+
 *   INA219 VIN-        -> RM3100 AVDD + DVDD   (breakout 3V3 / VCC)
 *   external 3.3 V (-) -> INA219 GND, RM3100 GND, Nucleo GND  (ONE common ground)
 *   INA219 VCC         -> 3.3 V (Nucleo 3V3 or the external supply)
 *   INA219 SDA/SCL     -> D4 (PB7) / D5 (PB6)
 *   RM3100 SDA/SCL     -> the same D4 / D5 (shared I2C1 bus, as on the flight board)
 *   RM3100 I2CEN       -> its own supply rail, SA0/SA1 -> GND for 0x20
 *
 * Note: any I2C pull-ups on the breakout that sit on the measured rail add
 * current whenever the bus is busy. This program polls the INA219 continuously,
 * so compare with an external meter and with the bus idle (blink image).
 *
 * Serial: 115200 8N1 on the ST-LINK virtual COM port.
 */
#include "board.h"
#include "clock.h"
#include "debug_uart.h"
#include "i2c.h"
#include "ina219.h"
#include "tick.h"
#include "rm3100.h"
#include <math.h>
#include <stdio.h>

#define WINDOW_MS     500    /* one averaging window = one printed line */
#define SHUNT_OHMS    0.1f   /* Adafruit INA219 breakout; change for a custom shunt */

int main(void)
{
  clock_init();
  tick_init();
  debug_uart_init(115200);

  printf("\n=== RM3100 power measurement (INA219) ===\n");

  i2c_init();    /* I2C1: D4 (SDA) / D5 (SCL), shared by INA219 and RM3100 */

  printf("I2C scan:");
  for (uint8_t a = 0x08; a < 0x78; a++) {
    if (i2c_probe(a) == 0) {
      printf(" 0x%02X", a);
    }
  }
  printf("\n");

  /* Without an INA219 (meter-only measurement) keep going: the RM3100 still runs,
   * and the lines just show B so you can see it is alive while you read the meter. */
  bool ina_ok = ina219_setup(INA219_ADDR);
  if (ina_ok) {
    printf("[OK] INA219 (0x%02X), 32 V range, %.2f ohm shunt, %d ms average per line.\n\n",
           INA219_ADDR, (double)SHUNT_OHMS, WINDOW_MS);
  } else {
    printf("[WARN] INA219 not detected at 0x%02X: meter-only mode (no current is measured here).\n\n",
           INA219_ADDR);
  }

  uint8_t revid = 0;
  uint8_t rm_addr = rm3100_setup(RM3100_RATE_37HZ, &revid);
  if (rm_addr) {
    printf("[OK] RM3100 running (0x%02X, REVID 0x%02X), continuous, 37 Hz.\n\n", rm_addr, revid);
  } else {
    printf("[WARN] RM3100 not detected at 0x20-0x23 (I2CEN tied high?); the current below is NOT the sensor's.\n\n");
  }

  /* Windows are scheduled against a fixed deadline, so the print time at the end
   * of one line comes out of the next window instead of stretching the period. */
  uint32_t deadline = millis() + WINDOW_MS;

  while (1) {
    float sum_bus = 0.0f, sum_shunt = 0.0f;
    int n = 0;

    while ((int32_t)(millis() - deadline) < 0) {
      if (!ina_ok) {
        delay_ms(1);
        continue;
      }
      float bus_v, shunt_mv, cur_ma, pwr_mw;
      if (ina219_read_at(INA219_ADDR, &bus_v, &shunt_mv, &cur_ma, &pwr_mw)) {
        sum_bus += bus_v;
        sum_shunt += shunt_mv;
        n++;
      }
    }

    deadline += WINDOW_MS;

    if (!ina_ok) {
      vec3f_t mm;
      bool fr;
      float b = 0.0f;
      if (rm_addr && rm3100_read(&mm, &fr)) {
        b = sqrtf(mm.x * mm.x + mm.y * mm.y + mm.z * mm.z);
      }
      printf("t=%lu ms  (meter-only)  B=%.2f uT\n", (unsigned long)millis(), (double)b);
      continue;
    }

    if (n == 0) {
      printf("t=%lu ms  INA219 read error\n", (unsigned long)millis());
      continue;
    }

    float bus_v     = sum_bus / (float)n;
    float shunt_uv  = (sum_shunt / (float)n) * 1000.0f;
    float current_ua = shunt_uv / SHUNT_OHMS;            /* uV / ohm = uA */
    float power_uw   = bus_v * current_ua;               /* V * uA = uW   */

    vec3f_t m;
    bool fresh;
    float b_ut = 0.0f;
    if (rm_addr && rm3100_read(&m, &fresh)) {
      b_ut = sqrtf(m.x * m.x + m.y * m.y + m.z * m.z);
    }

    printf("t=%lu ms  Vbus=%.3f V  shunt=%.1f uV  I=%.1f uA  P=%.1f uW  B=%.2f uT  (n=%d)\n",
           (unsigned long)millis(), (double)bus_v, (double)shunt_uv,
           (double)current_ua, (double)power_uw,
           (double)b_ut, n);
  }
}
