/*
 * power_samm10q.c - measure the current the u-blox SAM-M10Q GPS draws, using an INA219.
 *
 * Same method as the other power programs: the INA219 shunt reading is averaged
 * over each 500 ms window and printed with the bus voltage and power. The GPS is
 * configured the way geosat_fw does it (UBX-NAV-PVT + GGA/RMC over I2C/DDC) and
 * kept polled, and each line also shows the satellites used in the fix, so you can
 * line the current up with what the receiver is doing (acquiring vs tracking).
 *
 * The GPS may be on the shared I2C1 bus (D4/D5) or on its own bus (I2C3: SCL = A6/PA7,
 * SDA = D12/PB4). At boot the program scans both for 0x42 and uses whichever answers.
 * The INA219 is always on I2C1 (D4/D5).
 *
 * Wiring (high-side measurement, INA219 in series with the GPS supply):
 *   external 3.3 V (+) -> INA219 VIN+
 *   INA219 VIN-        -> GPS VCC (3V3 / VDD)
 *   external 3.3 V (-) -> INA219 GND, GPS GND, Nucleo GND  (ONE common ground)
 *   INA219 VCC         -> Nucleo 3V3
 *   INA219 SDA/SCL     -> D4 / D5
 *   GPS SDA/SCL        -> D4 / D5 (shared) or D12 / A6 (own bus); address 0x42
 *
 * Expect the current to change a lot over time: higher while searching for
 * satellites (cold start), lower once tracking. Record a few minutes with a clear sky
 * view, and use a longer window or the plot's mean/min/max rather than one reading.
 *
 * Without an INA219 it runs in meter-only mode, like the other power programs.
 *
 * Serial: 115200 8N1 on the ST-LINK virtual COM port.
 */
#include "board.h"
#include "clock.h"
#include "debug_uart.h"
#include "gps.h"
#include "gps_link.h"
#include "i2c.h"
#include "ina219.h"
#include "tick.h"
#include <stdio.h>

#define WINDOW_MS     500    /* one averaging window = one printed line */
#define SHUNT_OHMS    0.1f   /* Adafruit INA219 breakout; change for a custom shunt */

static i2c_bus_t s_gps_bus = I2C_BUS_1;

static void scan(const char *name, i2c_bus_t bus)
{
  i2c_select(bus);
  printf("%s scan:", name);
  for (uint8_t a = 0x08; a < 0x78; a++) {
    if (i2c_probe(a) == 0) {
      printf(" 0x%02X", a);
    }
  }
  printf("\n");
}

/* gps_poll() talks on whichever bus is selected, so always select the GPS bus around it
 * and put the INA219's bus back afterwards. */
static void gps_service(void)
{
  i2c_select(s_gps_bus);
  gps_poll();
  i2c_select(I2C_BUS_1);
}

int main(void)
{
  clock_init();
  tick_init();
  debug_uart_init(115200);

  printf("\n=== SAM-M10Q GPS power measurement (INA219) ===\n");

  i2c_init();    /* I2C1: D4 (SDA) / D5 (SCL) */
  i2c3_init();   /* I2C3: D12 (SDA) / A6 (SCL), for a GPS on its own bus */

  scan("I2C1", I2C_BUS_1);
  scan("I2C3", I2C_BUS_3);

  /* Find the GPS: 0x42 on I2C1 or on I2C3 */
  bool gps_found = false;
  i2c_select(I2C_BUS_1);
  if (i2c_probe(GPS_I2C_ADDR) == 0) {
    s_gps_bus = I2C_BUS_1;
    gps_found = true;
  } else {
    i2c_select(I2C_BUS_3);
    if (i2c_probe(GPS_I2C_ADDR) == 0) {
      s_gps_bus = I2C_BUS_3;
      gps_found = true;
    }
  }
  i2c_select(I2C_BUS_1);

  /* Without an INA219 (meter-only measurement) keep going: the GPS still runs,
   * and the lines just show its status while you read the meter. */
  bool ina_ok = ina219_setup(INA219_ADDR);
  if (ina_ok) {
    printf("[OK] INA219 (0x%02X), 32 V range, %.2f ohm shunt, %d ms average per line.\n\n",
           INA219_ADDR, (double)SHUNT_OHMS, WINDOW_MS);
  } else {
    printf("[WARN] INA219 not detected at 0x%02X: meter-only mode (no current is measured here).\n\n",
           INA219_ADDR);
  }

  if (gps_found) {
    i2c_select(s_gps_bus);
    gps_link_init();
    bool ack = gps_setup(1000);
    i2c_select(I2C_BUS_1);
    printf("[OK] SAM-M10Q at 0x%02X on %s%s.\n\n", GPS_I2C_ADDR,
           s_gps_bus == I2C_BUS_3 ? "I2C3 (own bus)" : "I2C1 (shared bus)",
           ack ? ", configured (UBX ACK)" : ", did NOT ACK the config (still powered and running)");
  } else {
    printf("[WARN] SAM-M10Q (0x%02X) not found on I2C1 or I2C3: check SDA/SCL, 3V3, GND.\n"
           "       The current below is NOT the GPS's if it is not powered through the INA219.\n\n",
           GPS_I2C_ADDR);
  }

  /* Windows are scheduled against a fixed deadline, so the print time at the end
   * of one line comes out of the next window instead of stretching the period. */
  uint32_t deadline = millis() + WINDOW_MS;

  while (1) {
    float sum_bus = 0.0f, sum_shunt = 0.0f;
    int n = 0;

    while ((int32_t)(millis() - deadline) < 0) {
      if (gps_found) {
        gps_service();   /* rate-limited inside the link: one I2C poll per 100 ms */
      }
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

    const gps_fix_t *fix = gps_get();
    int sats = fix->sats;

    if (!ina_ok) {
      printf("t=%lu ms  (meter-only)  S=%d sat  fix=%u  chars=%lu\n", (unsigned long)millis(),
             sats, (unsigned)fix->fix_type, (unsigned long)fix->chars_processed);
      continue;
    }

    if (n == 0) {
      printf("t=%lu ms  INA219 read error\n", (unsigned long)millis());
      continue;
    }

    float bus_v      = sum_bus / (float)n;
    float shunt_uv   = (sum_shunt / (float)n) * 1000.0f;
    float current_ua = shunt_uv / SHUNT_OHMS;            /* uV / ohm = uA */
    float power_uw   = bus_v * current_ua;               /* V * uA = uW   */

    printf("t=%lu ms  Vbus=%.3f V  shunt=%.1f uV  I=%.1f uA  P=%.1f uW  S=%d sat  (n=%d)\n",
           (unsigned long)millis(), (double)bus_v, (double)shunt_uv,
           (double)current_ua, (double)power_uw, sats, n);
  }
}
