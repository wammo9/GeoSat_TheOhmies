# GeoSat sensor module firmware, Rev 3.1 (STM32L4, bare-metal LL)

Rev 3.1 change: adds LoRa sending through an **Ebyte E32** UART LoRa module.
`geosat_fw` sends a 58-byte demo packet every 10 s (on-node 10-second statistics +
temperature, supply, GPS), decoded on the laptop by `hil/decode_lora.py`; a text
mode like the team's Arduino sketch is one `#define` away. See "E32 LoRa radio" below.
Built on Rev 3.0, so it keeps Rev 3.0's `src/app/power/` current-measurement
firmware (`power_tmp117`; see `src/app/power/README.md`). The `hil/` scripts are the
newer versions (Allan detection range in `test_mag_noise.py`, TMP117-only plot in
`test_temp.py`).

Rev 3.0 change: adds `src/app/power/` (INA219-based current measurement, first
target `power_tmp117`).

Rev 2.4 change: adds the ADXL355 low-noise accelerometer (EVAL-ADXL355-PMDZ) on
SPI1, in `geosat_fw` and the HIL image, plus `hil/test_accel_noise.py` and
two-sensor `hil/test_accel.py`. See "ADXL355 accelerometer" below. The Nucleo's
green LED no longer blinks in `geosat_fw` / `geosat_hil`: its pin (PB3) is now SPI SCK.

Rev 2.3 change: adds the PNI RM3100 magnetometer (I2C 0x20) next to the LIS3MDL,
in `geosat_fw` and the HIL image, plus `hil/test_mag_noise.py` and two-sensor
`hil/test_mag.py`. See "RM3100 magnetometer" below.
Rev 2.2 change: adds `geosat_hil`, the hardware-in-the-loop test image, and the
Python test suite in `hil/` (ported from the Rev 1 suite). See "8. HIL tests".
Rev 2.1 change: GPS is now the u-blox SAM-M10Q (was the Adafruit Ultimate GPS v3).
See "SAM-M10Q GPS" below.

Port of the XIAO ESP32-C6 Arduino sketch to the STM32L432KC (NUCLEO-L432KC) /
STM32L433CCT6 flight board. CMSIS + ST LL drivers, arm-none-eabi-gcc, CMake,
no STM32CubeIDE and no HAL.

Three firmware images:

| Target       | What it does                                                        |
|--------------|---------------------------------------------------------------------|
| `blink`      | LED + `printf` over the ST-LINK USB serial. Flash this first.        |
| `geosat_fw`  | The full port: TMP117, LSM6DSOX, LIS3MDL, RM3100, ADXL355, INA219, SAM-M10Q GPS, E32 LoRa. |
| `geosat_hil` | Test image: boots idle, streams data on command for the `hil/` scripts. |
| `power_tmp117` | Rev 3.0 power test: INA219 measures the TMP117's supply current. |

---

## 1. One-time setup (Apple Silicon Mac)

```bash
# Arm GNU toolchain. Use the CASK, not `brew install arm-none-eabi-gcc`
# (the formula has no newlib, so printf/libc won't link).
brew install --cask gcc-arm-embedded

brew install cmake ninja open-ocd
```

Check it:

```bash
arm-none-eabi-gcc --version     # should print 13.x or 14.x
openocd --version
```

If `arm-none-eabi-gcc` isn't found, add the toolchain to your PATH in `~/.zshrc`
(the version folder may differ; `ls /Applications/ArmGNUToolchain`):

```bash
export PATH="/Applications/ArmGNUToolchain/14.2.rel1/arm-none-eabi/bin:$PATH"
```

VS Code extensions (it will prompt you from `.vscode/extensions.json`):
CMake Tools, C/C++, Cortex-Debug, Serial Monitor.

## 2. Build

Open the `geosat-fw` folder in VS Code. CMake Tools picks the **Debug
(NUCLEO-L432KC)** preset. The first configure downloads the ST/CMSIS/sensor
driver sources into `build/_deps` (needs internet once, ~1 min).

Build with **Cmd+Shift+B**, or from the terminal:

```bash
cmake --preset debug
cmake --build --preset debug
```

Output lands in `build/debug/`: `blink.elf/.bin/.hex`, `geosat_fw.elf/.bin/.hex`, and `.map` files.

## 3. Flash blink

Plug the Nucleo into USB. Pick one:

- **VS Code:** Cmd+Shift+P → *Tasks: Run Task* → **Flash blink**
- **Terminal:**
  ```bash
  openocd -f interface/stlink.cfg -f target/stm32l4x.cfg \
          -c "program build/debug/blink.elf verify reset exit"
  ```
- **No tools at all:** the Nucleo shows up as a USB drive called `NODE_L432KC`.
  Drag `build/debug/blink.bin` onto it.

The green LED LD3 should toggle every 500 ms.

## 4. See the serial output

The ST-LINK exposes a USB serial port wired to USART2 (115200 8N1).

- **VS Code:** Serial Monitor tab → port `/dev/tty.usbmodem…` → 115200 → Start
- **Terminal:** `screen /dev/tty.usbmodem* 115200` (quit: Ctrl-A then K, then y)

Expected:

```
=== NUCLEO-L432KC blink ===
SYSCLK = 16000000 Hz
float printf check: pi ~= 3.1416
tick 0  (uptime 3 ms)
tick 1  (uptime 503 ms)
```

If you see that, the toolchain, linker script, clocks, SysTick, flashing and
UART are all good.

## 5. Debugging

Press **F5** and pick *Debug blink* or *Debug geosat_fw*. It builds, flashes
through OpenOCD, and stops at `main()`. Breakpoints, stepping and variable
watches all work.

## 6. Wire the sensors and flash `geosat_fw`

| Signal       | Nucleo pin | MCU pin | XIAO pin it replaces |
|--------------|-----------:|---------|----------------------|
| I2C SDA      | D4         | PB7     | D4                   |
| I2C SCL      | D5         | PB6     | D5                   |
| SAM-M10Q GPS (I2C 0x42) | D4 / D5 (shared bus) | PB7 / PB6 | UART GPS on D0/D1 (UART still available, see below) |
| TMP117 (I2C, 0x48) | D4 / D5 (shared bus) | PB7 / PB6 | replaces the TMP36 on A0 |
| RM3100 (I2C, 0x20) | D4 / D5 (shared bus) | PB7 / PB6 | new in 2.3; I2CEN -> 3V3, SSN/SO -> GND |
| ADXL355 (SPI1) | D13 SCLK, D12 MISO, D11 MOSI, D10 CS | PB3, PB4, PB5, PA11 | new in 2.4; PMOD pinout below |
| 3V3 / GND    | 3V3 / GND  |         |                      |

- **Don't use A4/A5.** Solder bridges SB16/SB18 connect them to D4/D5 (PB7/PB6).
- The Nucleo's pins are 3.3 V only. Your breakouts already are.

Then run **Flash geosat_fw** and open the serial monitor. At boot it scans the
I2C bus, so a missing sensor shows up immediately. The LIS3MDL is probed at
both 0x1E and 0x1C: the old code used 0x1E but printed 0x1C.

## 7. Building for the STM32L433CCT6 flight board

Select the **Debug (STM32L433CCT6 flight board)** preset (or
`cmake --preset flight-debug`). It changes the device define and startup file.
The linker script already fits both chips. Re-check `src/board.h` against the
flight board's schematic; that file is the only place pins live.

---

## 8. HIL tests

Same workflow as the Rev 1 suite: flash the test image, then each Python script
walks you through the physical steps, captures data, and writes plots plus a
PASS/FAIL `report.txt`. Full details in `hil/README.md`.

```bash
cmake --build --preset debug
openocd -f interface/stlink.cfg -f target/stm32l4x.cfg \
        -c "program build/debug/geosat_hil.elf verify reset exit"   # or Tasks: Flash geosat_hil
cd hil && python3 -m venv .venv && source .venv/bin/activate && pip install -r requirements.txt
python test_smoke.py
```

The protocol lives in `src/app/hil_proto.c` (parser + data-line formats, no
hardware access). `tests/host/` checks it on your laptop against the Python
field lists, so the firmware and scripts can't drift apart:

```bash
cd tests/host
cc -std=c11 -Wall -Wextra -I../../src/app -I../../src/drivers \
   test_hil_proto.c ../../src/app/hil_proto.c -lm -o test_hil_proto
./test_hil_proto > lines.txt && python3 check_lines.py lines.txt
```

## Project layout

```
CMakeLists.txt, CMakePresets.json
cmake/arm-none-eabi.cmake   toolchain + CPU flags
cmake/deps.cmake            pinned third-party sources (fetched at configure)
linker/stm32l43x_flash.ld   256K flash / 64K RAM
src/board.h                 ALL pin assignments + I2C addresses
src/platform/               clock, tick, debug UART, I2C, ADC, GPS UART, syscalls
src/drivers/                imu (ST drivers glue), ina219, tmp117, ubx (u-blox protocol), gps_link (I2C/UART), gps (UBX + minmea)
src/app/blink.c, main.c     the firmware images
src/app/hil.c, hil_proto.c  HIL test image (hardware side / protocol side)
hil/                        Python HIL test scripts (run on your laptop)
tests/host/                 PC unit test for the HIL protocol
```

## Arduino → STM32 mapping

| Arduino / ESP32                   | Here                                                           |
|-----------------------------------|----------------------------------------------------------------|
| `Serial.printf`                   | `printf` → USART2 → ST-LINK USB serial (`syscalls.c`)           |
| `millis()`                        | `millis()` from 1 ms SysTick (`tick.c`)                          |
| `Wire` @ 400 kHz                  | `i2c.c` (LL, blocking with timeouts)                            |
| TMP36 + `analogReadMilliVolts`    | TMP117 over I2C (`tmp117.c`); `adc.c` now only tracks VDDA via VREFINT |
| `Adafruit_LSM6DSOX` / `LIS3MDL`   | ST's official `lsm6dsox-pid` / `lis3mdl-pid` drivers (`imu.c`)   |
| `Adafruit_INA219`                 | `ina219.c`, same 32 V / 2 A calibration                          |
| `HardwareSerial` + `TinyGPSPlus`  | I2C (or USART1) link + UBX-NAV-PVT parser, `minmea` NMEA fallback (`gps_link.c`, `ubx.c`, `gps.c`)|

## SAM-M10Q GPS

**Default link: I2C**, address 0x42, on the shared sensor bus.

| SAM-M10Q | Nucleo | MCU |
|----------|--------|-----|
| SDA      | D4     | PB7 |
| SCL      | D5     | PB6 |
| 3V3/GND  | 3V3/GND|     |

On the SparkFun breakout a Qwiic cable works. Leave PPS, RST, INT and SAFE
unconnected.

- **Boot:** `gps_setup()` sends one UBX-CFG-VALSET (RAM layer, so it's redone
  every boot) that turns on UBX-NAV-PVT and turns off GLL/GSA/GSV/VTG on the I2C
  port. GGA and RMC stay on as a fallback. Expect 0x42 in the I2C scan, then
  `[OK] SAM-M10Q configured (UBX ACK)`.
- **Polling:** the firmware reads the module's byte count (registers 0xFD/0xFE)
  about 10 times a second and drains the data stream (0xFF) in 64-byte reads.
  Bytes that don't fit stay on the module until the next poll.
- **Output:** position (7 decimals), altitude, satellites, fix type, the
  receiver's own accuracy estimate (hAcc/vAcc), pDOP and UTC time.
- **Clock stretching:** u-blox modules may stretch SCL for up to 20 ms, so the
  I2C timeout is now 25 ms.
- **UART instead:** configure with `-DGPS_LINK_I2C=OFF` (or add
  `"GPS_LINK_I2C": "OFF"` to a preset). Then wire module TXD to D0 (PA10) and
  RXD to D1 (PA9), at 9600 baud.
- **Flight board:** the GPS moves to its own I2C bus there. Point it at that
  bus's peripheral and pins in `board.h` / `i2c.c`, and route TXD/RXD to test
  pads for u-center debugging.
- **Hardware notes:** don't load TIMEPULSE/PPS at power-up (it is tied to
  SAFEBOOT_N), and don't put a capacitor on RESET_N. The SparkFun board adds
  2.2 kΩ pull-ups to the bus; open its I2CPUR jumper if the bus misbehaves.

## RM3100 magnetometer

PNI RM3100 breakout on the shared I2C bus, alongside the LIS3MDL so the two can be
compared on the bench.

| RM3100 breakout | Connect to |
|-----------------|------------|
| SCL / SDA       | D5 / D4 (PB6 / PB7) |
| I2CEN           | 3V3 (low selects SPI) |
| SSN (= SA0), SO/MISO (= SA1) | GND -> address 0x20 (0x21-0x23 with them high; all four are probed). Don't leave them floating. |
| AVDD, DVDD      | 3V3 |
| GND             | GND |
| DRDY            | leave unconnected (the driver polls STATUS) |

- **Driver:** `src/drivers/rm3100.c`. Cycle count 200 on every axis (75 LSB/uT, about
  15 nT noise per conversion), continuous measurement mode. `geosat_fw` runs it at
  37 Hz and the HIL image at 75 Hz.
- **Output:** uT in floats, or `rm3100_read_raw()` for the 24-bit counts (the compact form
  to log or send). `fresh` tells you if a new conversion finished since the last read.
- **Boot log:** `[OK] RM3100 initialized (0x20, REVID 0x22)`. A different REVID still works;
  it's printed so you can tell if the part isn't what the driver expects.
- **Flight firmware:** for the 10 Hz duty cycle, either average every conversion in each
  100 ms window, or raise the cycle count; reading a single cycle-count-200 conversion per
  100 ms gives about 3x the noise of the averaged figure (`hil/test_mag_noise.py` reports both).

## ADXL355 accelerometer

### On I2C (Rev 3.1 default: custom breakout with the bare chip)

The ADXL355 speaks I2C as well as SPI, with the same registers and data. Rev 3.1
reads it on the shared I2C1 bus (`ADXL355_BUS_I2C 1` in `src/board.h`; set it to 0
for the PMOD eval board on SPI, described further down).

| ADXL355 pin | Name | Connect to | Why |
|---|---|---|---|
| 1 | CS/SCL | **D5** (PB6, SCL) | I2C clock |
| 2 | SCLK/VSSIO | **GND** | Tied to VSSIO = I2C mode (driven as a clock = SPI mode) |
| 3 | MOSI/SDA | **D4** (PB7, SDA) | I2C data |
| 4 | MISO/ASEL | **GND** → address 0x1D (or 3V3 → 0x53) | Address select; both are probed |
| 5 | VDDIO | 3V3 | I/O supply |
| 6 | VSSIO | GND | |
| 7 | RESERVED | GND or open | |
| 8 | V1P8DIG | 0.1 µF to GND only | Internal 1.8 V regulator output, never a supply |
| 9 | VSS | GND | |
| 10 | V1P8ANA | 0.1 µF to GND only | Same as pin 8 |
| 11 | VSUPPLY | 3V3 | Main supply |
| 12–14 | INT1, INT2, DRDY | Open (optional) | Not used yet |

No extra pull-ups: the bus already has them. At boot you should see
`[OK] ADXL355 initialized (I2C 0x1D, ...)`, and `0x1D` in the I2C scan.
`python diag_i2c.py` names it in the scan and prints this pin list if it's missing.

Reading it over I2C at 400 kHz takes ~0.4 ms per sample, fine for 125 Hz. The
noise is the same as on SPI: the bus only carries the finished numbers.

### On SPI (PMOD eval board)

Analog Devices EVAL-ADXL355-PMDZ, a 12-pin PMOD board (extended SPI), on SPI1.

| PMOD pin | Signal | Nucleo-L432KC |
|----------|--------|---------------|
| 1  | CS    | D10 (PA11) |
| 2  | MOSI  | D11 (PB5) |
| 3  | MISO  | D12 (PB4) |
| 4  | SCLK  | D13 (PB3) |
| 5, 11 | DGND | GND |
| 6, 12 | VDD  | 3V3 |
| 10 | DRDY  | D9 (PA8), optional: the driver reads STATUS over SPI |
| 7, 9 | INT1, INT2 | leave unconnected |
| 8  | NC    | - |

Pins 1-6 are one row of the header and 7-12 the other, with pin 1 marked on the board.
Connect both VDD pins and both GND pins.

- **Driver:** `src/drivers/adxl355.c` on `src/platform/spi.c` (SPI mode 0, 4 MHz). It
  checks the three ID registers (0xAD / 0x1D / 0xED), sets +/-2 g (256,000 LSB/g,
  3.9 ug per count), 125 Hz output with the low-pass at ODR/4, and starts measuring.
- **Output:** m/s^2 in floats, or `adxl355_read_raw()` for the 20-bit counts (the compact
  form to log or send). `fresh` says a new sample was ready. On-chip temperature too.
- **Boot log:** `[OK] ADXL355 initialized (SPI1, +/-2 g, 125 Hz)`. On `[FAIL]` the message
  prints the PARTID it read: 0x00 or 0xFF means nothing is answering (wiring or power).
- **LED:** PB3 is both D13/SPI SCK and the Nucleo's LD3, so the LED shows SPI activity
  instead of a heartbeat. `blink` still blinks it.
- **Flight board:** give the ADXL355 its own SPI bus (the LoRa radio and flash share the
  other one) so its samples are never held up.

## Next steps (low-power pass)

1. Voltage Range 2 and a lower MSI when idle.
2. LSE + MSI PLL-mode for an accurate clock.
3. RTC wakeup + Stop 2 instead of SysTick + `__WFI()`.
4. Move the GPS to LPUART1 so it can receive while the MCU is in Stop 2.
5. Put the sensors in power-down or low ODR between samples.


---

## E32 LoRa radio (Rev 3.1)

The E32 is a complete radio module (SX127x LoRa chip plus its own MCU). The STM32
only writes text to its UART; the module turns it into LoRa packets. Same as the
Arduino sketch with `LoRa_E32` in transparent mode.

### Wiring (NUCLEO-L432KC)

| E32 pin | Nucleo pin | STM32 | Notes |
|---|---|---|---|
| RXD | D1 | PA9 (USART1 TX) | Direct: E32 I/O is 3.3 V, so no level shifter (the Uno needed one) |
| TXD | D0 | PA10 (USART1 RX) | |
| M0 | A0 | PA0 | Mode select. Or tie M0 and M1 to GND (then set `E32_HAS_MODE_PINS 0` in `board.h`) |
| M1 | A1 | PA1 | |
| AUX | A2 | PA3 | HIGH = idle. If not wired, set `E32_HAS_AUX 0` (fixed delays instead) |
| VCC | 5V or 3V3 | | Check your module's datasheet; full TX power may need 5 V. TX draws ~100+ mA |
| GND | GND | | |

USART1 is free because the GPS is read over I2C (`GPS_LINK_I2C=ON`, the default).
With `-DGPS_LINK_I2C=OFF` the GPS takes USART1 back and LoRa is skipped.

### Two modes (`LORA_PACKET_MODE` in `src/app/main.c`)

| Mode | What's sent | Receiver |
|---|---|---|
| `1` (default): **demo packet** | One 58-byte binary packet every 10 s: 10-second statistics computed on the node | `receiver/ReceiveRF_Packets` + `hil/decode_lora.py` |
| `0`: text | Short text lines every 2 s (`#12 T25.68 B20.1,-5.3,45.2 A0.01,-0.02,9.81`) | The team's text receiver, as-is |

### Demo packet (default)

A cut-down version of the flight packet format. Between sends the node samples
the ADXL355 at every 125 Hz sample and the RM3100 at ~37 Hz (new samples only), and
keeps running sums. Every 10 s it packs:

| Bytes | Field | Unit |
|---|---|---|
| 0–9 | type `0xD1`, node, seq, uptime, flags, window length | — |
| 10–13 | TMP117 temperature, supply VDDA | 0.01 °C, mV |
| 14–27 | accel mean (tilt), accel rms (shaking), accel peak | 0.1 mg, µg, µg |
| 28–45 | mag mean, mag standard deviation | nT, 0.1 nT |
| 46–55 | GPS lat, lon, fix type, satellites | 10⁻⁷ deg |
| 56–57 | CRC-16 | — |

Full layout: `src/app/demo_packet.h`. Each packet is exactly one E32 transmission.

Node serial monitor, every 10 s:

```
LoRa packet #12 (58 B, window 10s: 1243 accel + 370 mag samples): D1 01 0C 00 ...
  T=25.68C  acc rms 68/71/55 ug peak 412 ug  B 20.123,-5.300,45.211 uT  GPS fix
LoRa:          handed off to module
```

Receiver side:

1. Flash `receiver/ReceiveRF_Packets/ReceiveRF_Packets.ino` to the receiver Uno
   (same wiring as the team's receiver). It prints each packet as `PKT 58 D1 01 ...`.
2. Close the Arduino serial monitor, then on the laptop:
   ```bash
   cd hil && source .venv/bin/activate
   python decode_lora.py --port /dev/tty.usbmodemXXXX    # the Uno's port: ls /dev/tty.usb*
   ```
   One line per packet, CRC checked, lost packets counted from the sequence numbers,
   everything logged to `results/lora_<date_time>/packets.csv`.
   `--hex "D1 01 ..."` decodes one packet by hand; `--from-file log.txt` decodes a saved log.

The packing (C) and decoding (Python) are checked against each other on the
laptop: see "Host test" below.

### Boot message

With M0/M1 wired the firmware reads the module's settings back at boot:

```
[OK] E32 LoRa: addr 0x0000 ch 0x0F uart 9600 8N1 air 2.4k transparent pwr max.
     The receiver must use the same channel, air rate and address.
```

Anything the E32 receives over the air prints as `LoRa RX: ...`.

### Host test (demo packet)

```bash
cd tests/host
cc -std=c11 -Wall -I../../src/app test_demo_packet.c ../../src/app/demo_packet.c -lm -o test_demo_packet
./test_demo_packet > pk.txt && python3 check_demo_packet.py pk.txt
```

Packs known values in C, decodes them with `hil/decode_lora.py`, checks every field,
the clamping at range limits, and that the CRC rejects a corrupted byte.

### Troubleshooting

| Symptom | Likely cause |
|---|---|
| `[FAIL] E32 LoRa not answering` | TX/RX swapped (STM32 TX goes to E32 **RXD**), M0/M1 not wired or not low, no power |
| `error sending: module busy (AUX low)` | AUX not wired (set `E32_HAS_AUX 0`), or the module isn't powered |
| Sends OK, receiver silent | Different channel / air rate / address between the two modules; check the boot line |
| Receiver shows messages split in two | A message over 58 bytes (shouldn't happen) or a receiver reading with a short timeout |

### Code

| File | What it does |
|---|---|
| `src/drivers/e32.c/.h` | USART1 at 9600 8N1, M0/M1 mode control, AUX busy wait, config read-back (`C1 C1 C1`), RX interrupt ring buffer |
| `src/app/main.c` | `sample_sensors()` feeds the window statistics; `lora_send_packet()` packs and sends every 10 s; `lora_send_cycle()` is text mode; `lora_poll_rx()` prints received data |
| `src/app/demo_packet.c/.h` | Packet layout and packing (pure C, host-tested) |
| `hil/decode_lora.py` | Laptop decoder: receiver serial → fields, CRC check, lost packets, CSV |
| `receiver/ReceiveRF_Packets/` | Uno receiver sketch: prints each packet as a hex line |
| `src/board.h` | E32 pins, `E32_HAS_MODE_PINS`, `E32_HAS_AUX` |
