/*
 * power_adxl355.c - measure the current the ADXL355 accelerometer board draws, using an INA219.
 *
 * Same method as power_rm3100.c / power_tmp117.c: the ADXL355 is started the way
 * geosat_fw does (I2C, +/-2 g, 125 Hz), then the INA219 shunt reading is averaged
 * over each 500 ms window and printed with the bus voltage, power and the
 * acceleration magnitude |a| (about 9.8 m/s^2 when still) so you can see it is alive.
 * Without an INA219 it runs in meter-only mode, like the other power programs.
 *
 * Wiring (high-side measurement, INA219 in series with the board's 3.3 V):
 *   external 3.3 V (+) -> INA219 VIN+
 *   INA219 VIN-        -> accel board J1 pin 8 (3.3V)
 *   external 3.3 V (-) -> INA219 GND, accel J1 pin 9 (GND), Nucleo GND  (ONE common ground)
 *   INA219 VCC         -> Nucleo 3V3
 *   INA219 SDA/SCL     -> D4 (PB7) / D5 (PB6)
 *   accel J1 pin 6 (MOSI/SDA) -> D4,  J1 pin 4 (SCL) -> D5,  J1 pin 7 (MISO/ASEL) -> GND (0x1D)
 *   SW1 jumper installed (I2C mode); SCK, INT1, INT2, DRDY unconnected.
 *
 * What is included in the reading: the whole Rev3-Board2-Accel PCB, not only the
 * chip. With SW1 closed, R1 (1 k) from 3.3 V to the grounded SCLK net draws about
 * 3.3 mA, and LED1 + R5 add more; the ADXL355 itself is only ~0.2 mA. Subtract
 * those (or lift R1 / R5) to get the chip alone.
 *
 * Serial: 115200 8N1 on the ST-LINK virtual COM port.
 */
#include "board.h"
#include "clock.h"
#include "debug_uart.h"
#include "i2c.h"
#include "ina219.h"
#include "tick.h"
#include "adxl355.h"
#include <math.h>
#include <stdio.h>

#define WINDOW_MS     500    /* one averaging window = one printed line */
#define SHUNT_OHMS    0.1f   /* Adafruit INA219 breakout; change for a custom shunt */

int main(void)
{
  clock_init();
  tick_init();
  debug_uart_init(115200);

  printf("\n=== ADXL355 power measurement (INA219) ===\n");

  i2c_init();    /* I2C1: D4 (SDA) / D5 (SCL), shared by INA219 and ADXL355 */

  printf("I2C scan:");
  for (uint8_t a = 0x08; a < 0x78; a++) {
    if (i2c_probe(a) == 0) {
      printf(" 0x%02X", a);
    }
  }
  printf("\n");

  /* Without an INA219 (meter-only measurement) keep going: the ADXL355 still runs,
   * and the lines just show |a| so you can see it is alive while you read the meter. */
  bool ina_ok = ina219_setup(INA219_ADDR);
  if (ina_ok) {
    printf("[OK] INA219 (0x%02X), 32 V range, %.2f ohm shunt, %d ms average per line.\n\n",
           INA219_ADDR, (double)SHUNT_OHMS, WINDOW_MS);
  } else {
    printf("[WARN] INA219 not detected at 0x%02X: meter-only mode (no current is measured here).\n\n",
           INA219_ADDR);
  }

  uint8_t partid = 0;
  bool adx_ok = adxl355_setup(ADXL355_ODR_125HZ, &partid);
  if (adx_ok) {
    printf("[OK] ADXL355 running (" ADXL355_LINK_NAME ", PARTID 0x%02X), +/-2 g, 125 Hz.\n\n", partid);
  } else {
    printf("[WARN] ADXL355 not detected (PARTID read 0x%02X, expect 0xED): SW1 jumper, ASEL (J1 pin 7) -> GND, SDA/SCL; "
           "the current below is NOT the sensor's.\n\n", partid);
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
      float a = 0.0f;
      if (adx_ok && adxl355_read(&mm, &fr)) {
        a = sqrtf(mm.x * mm.x + mm.y * mm.y + mm.z * mm.z);
      }
      printf("t=%lu ms  (meter-only)  A=%.3f ms2\n", (unsigned long)millis(), (double)a);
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
    float acc = 0.0f;
    if (adx_ok && adxl355_read(&m, &fresh)) {
      acc = sqrtf(m.x * m.x + m.y * m.y + m.z * m.z);
    }

    printf("t=%lu ms  Vbus=%.3f V  shunt=%.1f uV  I=%.1f uA  P=%.1f uW  A=%.3f ms2  (n=%d)\n",
           (unsigned long)millis(), (double)bus_v, (double)shunt_uv,
           (double)current_ua, (double)power_uw,
           (double)acc, n);
  }
}
