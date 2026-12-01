/*
 * demo_packet.h - GeoSat demo LoRa packet (Rev 3.1), a cut-down version of the
 * flight packet format for first radio tests.
 *
 * One 58-byte binary packet (exactly one E32 transmission) every window:
 * statistics over the window computed on the node, plus temperature, supply
 * and GPS. Little-endian, no padding. Pure C (no hardware), so it is unit-
 * tested on the laptop against the Python decoder (hil/decode_lora.py).
 *
 *  off size type  field          unit / encoding
 *    0   1  u8    type           0xD1 = demo packet v1
 *    1   1  u8    node           node ID
 *    2   2  u16   seq            packet counter (gaps = lost packets)
 *    4   4  u32   uptime_s       seconds since boot
 *    8   1  u8    flags          bit0 TMP117, bit1 RM3100, bit2 ADXL355, bit3 GPS fix
 *    9   1  u8    window_s       length of the statistics window
 *   10   2  i16   temp           0.01 C            (INT16_MIN = no reading)
 *   12   2  u16   vdda           mV
 *   14   6  i16x3 acc_mean       0.1 mg  X,Y,Z     (tilt / gravity)
 *   20   6  u16x3 acc_rms        ug      X,Y,Z     (shaking about the mean)
 *   26   2  u16   acc_peak       ug                (largest |a - mean|, any axis)
 *   28  12  i32x3 mag_mean       nT      X,Y,Z
 *   40   6  u16x3 mag_std        0.1 nT  X,Y,Z
 *   46   4  i32   lat            1e-7 deg
 *   50   4  i32   lon            1e-7 deg
 *   54   1  u8    fix_type       0 none, 2 = 2D, 3 = 3D
 *   55   1  u8    sats
 *   56   2  u16   crc            CRC-16/CCITT-FALSE over bytes 0..55
 *
 * Values that don't fit are clamped (e.g. acc_rms > 65.5 mg reads 65535).
 */
#ifndef DEMO_PACKET_H
#define DEMO_PACKET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DEMO_PACKET_TYPE 0xD1U
#define DEMO_PACKET_LEN  58U

#define DEMO_FLAG_TMP  0x01U
#define DEMO_FLAG_MAG  0x02U
#define DEMO_FLAG_ACC  0x04U
#define DEMO_FLAG_GPS  0x08U

/* Inputs in physical units; the packer scales, rounds and clamps. */
typedef struct {
  uint8_t  node;
  uint16_t seq;
  uint32_t uptime_s;
  uint8_t  window_s;
  bool     tmp_ok, mag_ok, acc_ok, gps_ok;
  double   temp_c;
  uint16_t vdda_mv;
  double   acc_mean_g[3];
  double   acc_rms_g[3];
  double   acc_peak_g;
  double   mag_mean_ut[3];
  double   mag_std_ut[3];
  double   lat_deg, lon_deg;
  uint8_t  fix_type, sats;
} demo_fields_t;

/* Writes DEMO_PACKET_LEN bytes into out; returns DEMO_PACKET_LEN. */
size_t   demo_packet_pack(const demo_fields_t *f, uint8_t out[DEMO_PACKET_LEN]);
uint16_t demo_crc16(const uint8_t *data, size_t len);

#endif /* DEMO_PACKET_H */
