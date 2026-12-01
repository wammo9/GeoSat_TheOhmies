/*
 * demo_packet.c - pack the GeoSat demo LoRa packet (layout in demo_packet.h).
 */
#include "demo_packet.h"
#include <math.h>

uint16_t demo_crc16(const uint8_t *data, size_t len)
{
  uint16_t crc = 0xFFFFU;   /* CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF */
  for (size_t i = 0; i < len; i++) {
    crc ^= (uint16_t)((uint16_t)data[i] << 8);
    for (int b = 0; b < 8; b++) {
      crc = (crc & 0x8000U) ? (uint16_t)((crc << 1) ^ 0x1021U) : (uint16_t)(crc << 1);
    }
  }
  return crc;
}

/* Round and clamp a scaled value into an integer range. NaN -> fallback. */
static int64_t scale(double v, double per_unit, int64_t lo, int64_t hi, int64_t nan_value)
{
  if (isnan(v)) {
    return nan_value;
  }
  double x = round(v * per_unit);
  if (x < (double)lo) { return lo; }
  if (x > (double)hi) { return hi; }
  return (int64_t)x;
}

static void put_u8(uint8_t *p, size_t *o, uint32_t v)  { p[(*o)++] = (uint8_t)v; }
static void put_u16(uint8_t *p, size_t *o, uint32_t v) { put_u8(p, o, v); put_u8(p, o, v >> 8); }
static void put_u32(uint8_t *p, size_t *o, uint32_t v) { put_u16(p, o, v); put_u16(p, o, v >> 16); }

size_t demo_packet_pack(const demo_fields_t *f, uint8_t out[DEMO_PACKET_LEN])
{
  size_t o = 0;
  uint8_t flags = (uint8_t)((f->tmp_ok ? DEMO_FLAG_TMP : 0U) | (f->mag_ok ? DEMO_FLAG_MAG : 0U) |
                            (f->acc_ok ? DEMO_FLAG_ACC : 0U) | (f->gps_ok ? DEMO_FLAG_GPS : 0U));

  put_u8(out, &o, DEMO_PACKET_TYPE);
  put_u8(out, &o, f->node);
  put_u16(out, &o, f->seq);
  put_u32(out, &o, f->uptime_s);
  put_u8(out, &o, flags);
  put_u8(out, &o, f->window_s);

  int64_t temp = f->tmp_ok ? scale(f->temp_c, 100.0, -32767, 32767, INT16_MIN) : INT16_MIN;
  put_u16(out, &o, (uint32_t)(uint16_t)(int16_t)temp);
  put_u16(out, &o, f->vdda_mv);

  for (int i = 0; i < 3; i++) {   /* 0.1 mg */
    put_u16(out, &o, (uint32_t)(uint16_t)(int16_t)scale(f->acc_mean_g[i], 1e4, -32768, 32767, 0));
  }
  for (int i = 0; i < 3; i++) {   /* ug */
    put_u16(out, &o, (uint32_t)scale(f->acc_rms_g[i], 1e6, 0, 65535, 0));
  }
  put_u16(out, &o, (uint32_t)scale(f->acc_peak_g, 1e6, 0, 65535, 0));

  for (int i = 0; i < 3; i++) {   /* nT */
    put_u32(out, &o, (uint32_t)(int32_t)scale(f->mag_mean_ut[i], 1e3, INT32_MIN, INT32_MAX, 0));
  }
  for (int i = 0; i < 3; i++) {   /* 0.1 nT */
    put_u16(out, &o, (uint32_t)scale(f->mag_std_ut[i], 1e4, 0, 65535, 0));
  }

  put_u32(out, &o, (uint32_t)(int32_t)(f->gps_ok ? scale(f->lat_deg, 1e7, INT32_MIN, INT32_MAX, 0) : 0));
  put_u32(out, &o, (uint32_t)(int32_t)(f->gps_ok ? scale(f->lon_deg, 1e7, INT32_MIN, INT32_MAX, 0) : 0));
  put_u8(out, &o, f->fix_type);
  put_u8(out, &o, f->sats);

  put_u16(out, &o, demo_crc16(out, o));   /* o == 56 here */
  return o;                                /* 58 */
}
