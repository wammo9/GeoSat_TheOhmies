/*
 * main.c - GeoSat sensor module, Rev 3.1 (Rev 2.4 sensors + Ebyte E32 LoRa radio).
 *
 *   - GPS stream (UBX-NAV-PVT + NMEA) drained continuously
 *   - every 1 s: TMP117, LSM6DSOX, LIS3MDL, RM3100, ADXL355, INA219, GPS printed to serial
 *   - LoRa (E32, transparent mode). Anything the E32 receives over the air is
 *     printed as "LoRa RX: ...". Two modes (LORA_PACKET_MODE below):
 *
 *   1 (default) demo binary packet: the ADXL355 (every 125 Hz sample) and RM3100
 *     (~37 Hz) are sampled continuously; every WINDOW_S seconds their statistics
 *     (mean, rms/std, peak) plus temperature, supply and GPS are packed into one
 *     58-byte packet (src/app/demo_packet.h) and sent. Decode on the laptop with
 *     hil/decode_lora.py. A cut-down version of the flight packet format.
 *
 *   0 text messages every 2 s, the STM32 version of the Arduino sketch
 *     (each <= 58 bytes = one E32 packet; '#n' is a running count):
 *   S  every send   : #12 T25.68 B20.1,-5.3,45.2 A0.01,-0.02,9.81
 *                       TMP117 C, RM3100 uT, ADXL355 m/s^2 ('?' = sensor missing)
 *   G  every 5th    : #13 G40.007012,-105.263401 3D 12s   (or "#13 G nofix 4s")
 *   P  every 5th    : #14 P5.02V 152.3mA 764.0mW          (only if an INA219 is fitted)
 *
 * Serial output is on the ST-LINK virtual COM port at 115200 8N1.
 */
#include "board.h"
#include "clock.h"
#include "tick.h"
#include "debug_uart.h"
#include "i2c.h"
#include "adc.h"
#include "imu.h"
#include "ina219.h"
#include "tmp117.h"
#include "rm3100.h"
#include "spi.h"
#include "adxl355.h"
#include "gps.h"
#include "gps_link.h"
#include "e32.h"
#include "demo_packet.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define PRINT_INTERVAL_MS 1000U
#ifndef LORA_PACKET_MODE
#define LORA_PACKET_MODE  1       /* 1 = demo binary packet, 0 = text messages */
#endif
#define LORA_NODE_ID      1U      /* goes in every demo packet */
#define WINDOW_S          10U     /* demo packet: statistics window = send interval */
#define ACC_POLL_MS       8U      /* ADXL355 runs at 125 Hz: poll every sample */
#define MAG_POLL_MS       20U     /* RM3100 runs at ~37 Hz here */
#define G_MS2             9.80665
#define LORA_INTERVAL_MS  2000U   /* text mode: same 2 s cadence as the Arduino sketch */
#define LORA_EXTRA_EVERY  5U      /* GPS / power message every Nth send */
#define LORA_RX_GAP_MS    100U    /* received bytes followed by this much silence = one message */

static bool    tmp_ok;
static bool    lsm_ok;
static uint8_t lis_addr;   /* 0 = not found */
static bool    ina_ok;
static uint8_t rm_addr;   /* 0 = not found */
static bool    adxl_ok;
static bool    lora_ok;
static uint32_t lora_count;   /* messages sent (the '#n' in each message) */

/* ---- windowed statistics for the demo packet ---------------------------- */
/* Running sums per axis; mean, standard deviation and peak come out at the end
 * of the window. Doubles because 1 g of gravity sits on top of micro-g noise. */
typedef struct {
  double   sum[3], sumsq[3];
  float    min[3], max[3];
  uint32_t n;
} stats3_t;

static stats3_t s_acc;            /* g */
static stats3_t s_mag;            /* uT */
static vec3f_t  s_last_acc, s_last_mag;   /* latest reading, for the 1 s printout */
static bool     s_have_acc, s_have_mag;

static inline void stats_reset(stats3_t *st) { memset(st, 0, sizeof *st); }

static void stats_add(stats3_t *st, float x, float y, float z)
{
  const float v[3] = { x, y, z };
  for (int i = 0; i < 3; i++) {
    st->sum[i]   += v[i];
    st->sumsq[i] += (double)v[i] * v[i];
    if (st->n == 0U || v[i] < st->min[i]) { st->min[i] = v[i]; }
    if (st->n == 0U || v[i] > st->max[i]) { st->max[i] = v[i]; }
  }
  st->n++;
}

/* mean[i], std[i] (population), and the largest |x - mean| over all axes */
static inline void stats_result(const stats3_t *st, double mean[3], double sd[3], double *peak)
{
  *peak = 0.0;
  for (int i = 0; i < 3; i++) {
    mean[i] = st->n ? st->sum[i] / st->n : NAN;
    double var = st->n ? st->sumsq[i] / st->n - mean[i] * mean[i] : 0.0;
    sd[i] = var > 0.0 ? sqrt(var) : 0.0;
    if (st->n) {
      double up = st->max[i] - mean[i], down = mean[i] - st->min[i];
      if (up > *peak)   { *peak = up; }
      if (down > *peak) { *peak = down; }
    }
  }
}

/* Called every loop pass: read each sensor when its poll time is due and keep
 * only new (fresh) samples, so repeats don't shrink the measured noise. */
static void sample_sensors(void)
{
  static uint32_t last_acc, last_mag;
  uint32_t now = millis();
  vec3f_t v;
  bool fresh;

  if (adxl_ok && (now - last_acc) >= ACC_POLL_MS) {
    last_acc = now;
    if (adxl355_read(&v, &fresh)) {
      s_last_acc = v;
      s_have_acc = true;
      if (fresh) {
        stats_add(&s_acc, (float)(v.x / G_MS2), (float)(v.y / G_MS2), (float)(v.z / G_MS2));
      }
    }
  }
  if (rm_addr && (now - last_mag) >= MAG_POLL_MS) {
    last_mag = now;
    if (rm3100_read(&v, &fresh)) {
      s_last_mag = v;
      s_have_mag = true;
      if (fresh) {
        stats_add(&s_mag, v.x, v.y, v.z);
      }
    }
  }
}

static void i2c_scan(void)
{
  printf("I2C scan:");
  int found = 0;
  for (uint8_t a = 0x08; a < 0x78; a++) {
    if (i2c_probe(a) == 0) {
      printf(" 0x%02X", a);
      found++;
    }
  }
  printf(found ? "\n" : " (nothing - check wiring / pull-ups / SB16+SB18)\n");
}

static void setup(void)
{
  clock_init();
  tick_init();
  /* No LED heartbeat: PB3 (LD3) is SPI1 SCK for the ADXL355 since Rev 2.4 */
  debug_uart_init(115200);

  printf("\n=== NUCLEO-L432KC Multi-Sensor Initialization ===\n");
  printf("SYSCLK %lu Hz\n", (unsigned long)SystemCoreClock);

  /* 1. ADC, used only to measure the real supply voltage (VREFINT) */
  adc_init();

  /* 2. I2C bus @ 400 kHz */
  i2c_init();
  i2c_scan();

  /* 2b. TMP117 temperature sensor (continuous, 500 ms cycle, 8x averaged) */
  tmp_ok = tmp117_setup(TMP117_ADDR);
  printf(tmp_ok ? "[OK] TMP117 initialized (0x%02X).\n"
                : "[FAIL] TMP117 not detected at 0x%02X!\n", TMP117_ADDR);

  /* 3. LSM6DSOX */
  lsm_ok = lsm6dsox_setup(LSM6DSOX_ADDR);
  printf(lsm_ok ? "[OK] LSM6DSOX initialized (0x%02X).\n"
                : "[FAIL] LSM6DSOX not detected at 0x%02X!\n", LSM6DSOX_ADDR);

  /* 4. LIS3MDL - the ESP32 code used 0x1E but printed 0x1C, so try both */
  lis_addr = lis3mdl_setup(LIS3MDL_ADDR_A, LIS3MDL_ADDR_B);
  if (lis_addr) {
    printf("[OK] LIS3MDL initialized (0x%02X).\n", lis_addr);
  } else {
    printf("[FAIL] LIS3MDL not detected at 0x%02X or 0x%02X!\n", LIS3MDL_ADDR_A, LIS3MDL_ADDR_B);
  }

  /* 4b. RM3100 (continuous mode, cycle count 200, ~37 Hz) */
  uint8_t revid = 0;
  rm_addr = rm3100_setup(RM3100_RATE_37HZ, &revid);
  if (rm_addr) {
    printf("[OK] RM3100 initialized (0x%02X, REVID 0x%02X%s).\n", rm_addr, revid,
           revid == RM3100_REVID_EXPECTED ? "" : " - unexpected");
  } else {
    printf("[FAIL] RM3100 not detected at 0x20-0x23! (I2CEN tied to 3V3?)\n");
  }

  /* 4c. ADXL355 on SPI1 (+/-2 g, 125 Hz) */
  spi_init();
  uint8_t partid = 0;
  adxl_ok = adxl355_setup(ADXL355_ODR_125HZ, &partid);
  if (adxl_ok) {
    if (ADXL355_BUS_I2C) {
      printf("[OK] ADXL355 initialized (I2C 0x%02X, +/-2 g, 125 Hz).\n", adxl355_i2c_addr());
    } else {
      printf("[OK] ADXL355 initialized (SPI1, +/-2 g, 125 Hz).\n");
    }
  } else {
#if ADXL355_BUS_I2C
    printf("[FAIL] ADXL355 not found on I2C at 0x1D or 0x53 (PARTID 0x%02X, expect 0xED).\n"
           "       Check pin 1 CS/SCL -> D5, pin 3 MOSI/SDA -> D4, pin 2 SCLK/VSSIO -> GND,\n"
           "       pin 4 MISO/ASEL -> GND or 3V3, VSUPPLY + VDDIO -> 3V3, VSS/VSSIO -> GND.\n", partid);
#else
    printf("[FAIL] ADXL355 not detected on SPI1 (PARTID read 0x%02X, expect 0xED).\n"
           "       Check D13/D12/D11 = SCLK/MISO/MOSI, D10 = CS, 3V3 + GND.\n", partid);
#endif
  }

  /* 5. INA219 */
  ina_ok = ina219_setup(INA219_ADDR);
  printf(ina_ok ? "[OK] INA219 initialized (0x%02X).\n"
                : "[FAIL] INA219 not detected at 0x%02X!\n", INA219_ADDR);

  /* 6. GPS: open the link, then switch the SAM-M10Q to UBX-NAV-PVT output */
  gps_link_init();
  printf("[OK] GPS link: %s.\n", gps_link_describe());
  if (gps_setup(1000)) {
    printf("[OK] SAM-M10Q configured (UBX ACK): NAV-PVT + GGA/RMC.\n");
  } else {
#if GPS_LINK_I2C
    printf("[WARN] SAM-M10Q did not ACK config. Is 0x42 in the I2C scan above?\n"
           "       Check SDA/SCL, 3V3 and GND.\n");
#else
    printf("[WARN] SAM-M10Q did not ACK config. Check D1 (PA9) -> module RXD,\n"
           "       baud, and power. NMEA-only fallback still works if D0 is wired.\n");
#endif
  }
  /* 7. E32 LoRa module on USART1 (needs the GPS on I2C) */
#if GPS_LINK_I2C
  bool e32_answered = e32_init();
  lora_ok = true;   /* send anyway, like the Arduino sketch: errors show up per message */
  e32_config_t cfg;
  if (E32_HAS_MODE_PINS && e32_read_config(&cfg)) {
    char line[96];
    e32_format_config(&cfg, line, sizeof line);
    printf("[OK] E32 LoRa: %s.\n", line);
    printf("     The receiver must use the same channel, air rate and address.\n");
  } else if (e32_answered) {
    printf("[OK] E32 LoRa ready (USART1 @ %u; config read-back needs M0/M1 wired).\n",
           (unsigned)E32_BAUD);
  } else {
    printf("[FAIL] E32 LoRa not answering. Check D1 -> E32 RXD, D0 <- E32 TXD,\n"
           "       A0/A1 -> M0/M1 (or both tied to GND), A2 <- AUX, VCC + GND.\n"
           "       Sending anyway; each message will report its result.\n");
  }
#else
  printf("[SKIP] E32 LoRa: USART1 is used by the GPS (GPS_LINK_I2C=OFF).\n");
#endif
  printf("==================================================\n\n");
}

/* ------------------------------------------------------------------ LoRa */

#if !LORA_PACKET_MODE   /* text messages (the Arduino-style format) */
static uint32_t lora_cycles;  /* 2 s send cycles */

static void lora_send(const char *msg)
{
  printf("LoRa TX (%u B): %s\n", (unsigned)strlen(msg), msg);
  e32_status_t st = e32_send_str(msg);
  if (st == E32_OK) {
    printf("LoRa:          handed off to module\n");
  } else {
    printf("LoRa:          error sending: %s\n", e32_status_str(st));
  }
  lora_count++;
}

static void lora_send_cycle(void)
{
  char msg[112];   /* room for any field width; capped to one packet below */
  char t[12] = "?", b[32] = "?", a[32] = "?";
  unsigned n = (unsigned)(lora_count % 100000U);

  /* S: sensor summary. Field widths keep the worst case at 57 bytes. */
  int16_t raw;
  if (tmp_ok && tmp117_read_raw(&raw)) {
    snprintf(t, sizeof t, "%.2f", (double)tmp117_raw_to_c(raw));
  }
  vec3f_t v;
  bool fresh;
  if (rm_addr && rm3100_read(&v, &fresh)) {
    snprintf(b, sizeof b, "%.1f,%.1f,%.1f", (double)v.x, (double)v.y, (double)v.z);
  }
  if (adxl_ok && adxl355_read(&v, &fresh)) {
    snprintf(a, sizeof a, "%.2f,%.2f,%.2f", (double)v.x, (double)v.y, (double)v.z);
  }
  snprintf(msg, sizeof msg, "#%u T%s B%s A%s", n, t, b, a);
  msg[E32_MAX_PACKET] = '\0';        /* never more than one packet */
  lora_send(msg);

  if ((lora_cycles++ % LORA_EXTRA_EVERY) != 0U) {   /* cycle 0, 5, 10, ...: also G and P */
    return;
  }

  /* G: GPS position (sent right after S; e32_send waits for the module to finish S) */
  const gps_fix_t *fix = gps_get();
  n = (unsigned)(lora_count % 100000U);
  if (fix->location_valid) {
    snprintf(msg, sizeof msg, "#%u G%.6f,%.6f %uD %us", n, fix->lat_deg, fix->lon_deg,
             (unsigned)fix->fix_type, (unsigned)fix->sats);
  } else {
    snprintf(msg, sizeof msg, "#%u G nofix %us", n, (unsigned)fix->sats);
  }
  lora_send(msg);

  /* P: power, like the Arduino sketch (only with an INA219 fitted) */
  float bv, ma, mw;
  if (ina_ok && ina219_read(&bv, &ma, &mw)) {
    n = (unsigned)(lora_count % 100000U);
    snprintf(msg, sizeof msg, "#%u P%.2fV %.1fmA %.1fmW", n, (double)bv, (double)ma, (double)mw);
    lora_send(msg);
  }
}
#endif

#if LORA_PACKET_MODE
/* Demo packet: statistics over the last WINDOW_S seconds + slow sensors. */
static void lora_send_packet(void)
{
  demo_fields_t f;
  memset(&f, 0, sizeof f);
  f.node     = LORA_NODE_ID;
  f.seq      = (uint16_t)lora_count;
  f.uptime_s = millis() / 1000U;
  f.window_s = (uint8_t)WINDOW_S;

  int16_t raw;
  f.tmp_ok = tmp_ok && tmp117_read_raw(&raw);
  f.temp_c = f.tmp_ok ? (double)tmp117_raw_to_c(raw) : NAN;
  f.vdda_mv = (uint16_t)adc_read_vdda_mv();

  f.acc_ok = s_acc.n > 1U;
  stats_result(&s_acc, f.acc_mean_g, f.acc_rms_g, &f.acc_peak_g);
  f.mag_ok = s_mag.n > 1U;
  double mag_peak;
  stats_result(&s_mag, f.mag_mean_ut, f.mag_std_ut, &mag_peak);

  const gps_fix_t *fix = gps_get();
  f.gps_ok   = fix->location_valid;
  f.lat_deg  = fix->lat_deg;
  f.lon_deg  = fix->lon_deg;
  f.fix_type = fix->fix_type;
  f.sats     = (uint8_t)fix->sats;

  uint8_t pkt[DEMO_PACKET_LEN];
  size_t  len = demo_packet_pack(&f, pkt);

  printf("LoRa packet #%u (%u B, window %us: %lu accel + %lu mag samples):",
         (unsigned)f.seq, (unsigned)len, (unsigned)WINDOW_S,
         (unsigned long)s_acc.n, (unsigned long)s_mag.n);
  for (size_t i = 0; i < len; i++) {
    printf(" %02X", pkt[i]);
  }
  printf("\n  T=%.2fC  acc rms %.0f/%.0f/%.0f ug peak %.0f ug  B %.3f,%.3f,%.3f uT  %s\n",
         f.temp_c, f.acc_rms_g[0] * 1e6, f.acc_rms_g[1] * 1e6, f.acc_rms_g[2] * 1e6,
         f.acc_peak_g * 1e6, f.mag_mean_ut[0], f.mag_mean_ut[1], f.mag_mean_ut[2],
         f.gps_ok ? "GPS fix" : "no GPS fix");

  e32_status_t st = e32_send(pkt, len);
  printf("LoRa:          %s\n", st == E32_OK ? "handed off to module" : e32_status_str(st));
  lora_count++;
  stats_reset(&s_acc);   /* next window starts now */
  stats_reset(&s_mag);
}
#endif

/* Collect bytes the E32 received over the air; print once the burst ends. */
static void lora_poll_rx(void)
{
  static char     buf[E32_MAX_PACKET * 2 + 1];
  static uint16_t len;
  static uint32_t last_ms;

  int c;
  while ((c = e32_getc()) >= 0) {
    if (len < sizeof(buf) - 1U && c != '\r' && c != '\n') {
      buf[len++] = (char)c;
    }
    last_ms = millis();
  }
  if (len > 0U && (millis() - last_ms) >= LORA_RX_GAP_MS) {
    buf[len] = '\0';
    printf("LoRa RX: %s\n", buf);
    len = 0;
  }
}

static void print_readings(void)
{
  printf("---------------- SENSOR READINGS ----------------\n");

  if (tmp_ok) {
    int16_t raw;
    if (tmp117_read_raw(&raw)) {
      float t = tmp117_raw_to_c(raw);
      printf("TMP117 Temp:   %.3f C (%.3f F)\n", t, t * 1.8f + 32.0f);
    } else {
      printf("TMP117:        read error\n");
    }
  }
  printf("Supply VDDA:   %lu mV\n", (unsigned long)adc_read_vdda_mv());

  if (lsm_ok) {
    vec3f_t a, g;
    if (lsm6dsox_read(&a, &g)) {
      printf("Accel [m/s^2]: X=%.2f, Y=%.2f, Z=%.2f\n", a.x, a.y, a.z);
      printf("Gyro  [rad/s]: X=%.2f, Y=%.2f, Z=%.2f\n", g.x, g.y, g.z);
    } else {
      printf("LSM6DSOX:      read error\n");
    }
  }

  if (lis_addr) {
    vec3f_t m;
    if (lis3mdl_read(&m)) {
      printf("Mag    [uT]:   X=%.2f, Y=%.2f, Z=%.2f\n", m.x, m.y, m.z);
    } else {
      printf("LIS3MDL:       read error\n");
    }
  }

  /* RM3100 / ADXL355: latest sample from sample_sensors(), not a new read, so
   * the printout doesn't take fresh samples away from the packet statistics. */
  if (rm_addr) {
    if (s_have_mag) {
      const vec3f_t m = s_last_mag;
      printf("RM3100 [uT]:   X=%.3f, Y=%.3f, Z=%.3f\n", (double)m.x, (double)m.y, (double)m.z);
    } else {
      printf("RM3100:        read error\n");
    }
  }

  if (adxl_ok) {
    const vec3f_t a = s_last_acc;
    float t;
    if (s_have_acc && adxl355_read_temp(&t)) {
      printf("ADXL355 [m/s^2]: X=%.4f, Y=%.4f, Z=%.4f | %.1f C\n", (double)a.x, (double)a.y,
             (double)a.z, (double)t);
    } else {
      printf("ADXL355:       read error\n");
    }
  }

  if (ina_ok) {
    float v, i, p;
    if (ina219_read(&v, &i, &p)) {
      printf("INA219:        %.2f V | %.2f mA | %.2f mW\n", v, i, p);
    } else {
      printf("INA219:        read error\n");
    }
  }

  const gps_fix_t *fix = gps_get();
  printf("GPS:           ");
  if (fix->location_valid) {
    printf("Lat: %.7f, Lon: %.7f | Alt: %.1fm | Sats: %d\n",
           fix->lat_deg, fix->lon_deg, (double)fix->alt_m, fix->sats);
    if (fix->from_pvt) {
      printf("GPS quality:   %s fix | hAcc %.2fm | vAcc %.2fm | pDOP %.2f\n",
             fix->fix_type == 3U ? "3D" : (fix->fix_type == 2U ? "2D" : "other"),
             (double)fix->h_acc_m, (double)fix->v_acc_m, (double)fix->pdop);
    }
  } else {
    printf("Searching... (Sats: %d, Chars: %lu, NMEA: %lu, UBX: %lu, UBX err: %lu, link err: %lu)\n",
           fix->sats, (unsigned long)fix->chars_processed, (unsigned long)fix->sentences_ok,
           (unsigned long)fix->ubx_frames, (unsigned long)fix->ubx_errors,
           (unsigned long)gps_link_overflows());
  }
  if (fix->time_valid) {
    printf("GPS UTC:       %04u-%02u-%02u %02u:%02u:%02u\n",
           (unsigned)fix->year, (unsigned)fix->month, (unsigned)fix->day,
           (unsigned)fix->hour, (unsigned)fix->min, (unsigned)fix->sec);
  }
  printf("\n");
}

int main(void)
{
  setup();

  uint32_t last_print = millis();
  uint32_t last_lora = millis();
  while (1) {
    /* Parse whatever NMEA has arrived (ISR has been buffering it) */
    gps_poll();

    /* ADXL355 every 8 ms, RM3100 every 20 ms: feeds the packet statistics */
    sample_sensors();

    if ((millis() - last_print) >= PRINT_INTERVAL_MS) {
      last_print += PRINT_INTERVAL_MS;
      print_readings();
    }

#if LORA_PACKET_MODE
    if (lora_ok && (millis() - last_lora) >= WINDOW_S * 1000U) {
      last_lora += WINDOW_S * 1000U;
      lora_send_packet();
    }
#else
    if (lora_ok && (millis() - last_lora) >= LORA_INTERVAL_MS) {
      last_lora += LORA_INTERVAL_MS;
      lora_send_cycle();
    }
#endif
    if (lora_ok) {
      lora_poll_rx();
    }

    /* Sleep until the next interrupt (1 ms SysTick, or a GPS byte in UART mode).
     * First step toward low power; Stop 2 comes later. */
    __WFI();
  }
}
