/* Host test: pack demo packets with known values and print them as receiver
 * lines ("PKT 58 D1 ..."), for check_demo_packet.py to decode. */
#include "demo_packet.h"
#include <math.h>
#include <stdio.h>

static void emit(const demo_fields_t *f)
{
  uint8_t b[DEMO_PACKET_LEN];
  size_t n = demo_packet_pack(f, b);
  printf("PKT %u", (unsigned)n);
  for (size_t i = 0; i < n; i++) printf(" %02X", b[i]);
  printf("\n");
}

int main(void)
{
  demo_fields_t f = {
    .node = 1, .seq = 12, .uptime_s = 123456, .window_s = 10,
    .tmp_ok = true, .mag_ok = true, .acc_ok = true, .gps_ok = true,
    .temp_c = 25.68, .vdda_mv = 3301,
    .acc_mean_g = { 0.0012, -0.0023, 1.0001 },
    .acc_rms_g = { 68e-6, 71e-6, 55e-6 }, .acc_peak_g = 412e-6,
    .mag_mean_ut = { 20.1234, -5.3001, 45.2109 }, .mag_std_ut = { 0.0121, 0.0118, 0.0105 },
    .lat_deg = 40.0071234, .lon_deg = -105.2634012, .fix_type = 3, .sats = 12 };
  emit(&f);

  /* nothing working, values out of range, seq about to wrap */
  demo_fields_t g = { .node = 7, .seq = 65535, .uptime_s = 5, .window_s = 10,
    .temp_c = NAN, .vdda_mv = 3000,
    .acc_mean_g = { 5.0, -5.0, 0 }, .acc_rms_g = { 0.5, 0, 0 }, .acc_peak_g = 1.0,
    .mag_std_ut = { 100.0, 0, 0 }, .fix_type = 0, .sats = 3 };
  emit(&g);
  return 0;
}
