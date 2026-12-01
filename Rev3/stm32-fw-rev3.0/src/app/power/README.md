# Power measurement code

Firmware for measuring how much current a sensor draws, using an INA219 as the
current sensor. One file per sensor under test.

| File | Measures | CMake target |
|---|---|---|
| `power_tmp117.c` | TMP117 temperature sensor (INA219 at 0x40, TMP117 at 0x48) | `power_tmp117` |
| `power_rm3100.c` | RM3100 magnetometer (INA219 at 0x40, RM3100 at 0x20), also prints total field | `power_rm3100` |
| `power_adxl355.c` | ADXL355 accelerometer board (INA219 at 0x40, ADXL355 at 0x1D over I2C); includes the board's R1 / LED loads | `power_adxl355` |
| `power_samm10q.c` | u-blox SAM-M10Q GPS (0x42, on I2C1 or its own I2C3 bus; auto-detected); also prints satellites used | `power_samm10q` |

## Wiring (TMP117 test)

```
external 3.3 V (+) ──> INA219 VIN+
                       INA219 VIN-  ──> TMP117 VCC     (INA219 is in series)
external 3.3 V (-) ──> INA219 GND ── TMP117 GND ── Nucleo GND   (one common ground)
Nucleo 3V3 (or ext) ─> INA219 VCC
Nucleo D4 (PB7) ─────> INA219 SDA + TMP117 SDA
Nucleo D5 (PB6) ─────> INA219 SCL + TMP117 SCL
Nucleo powered from the Mac over USB
```

Your external meter goes in series in the same path (or measure across the
INA219 shunt). Do not also power the TMP117 from the Nucleo's 3V3.

## Build, flash, read

From `Rev3/stm32-fw-rev3.0/` (one-time toolchain setup is in the main README, section 1):

```bash
cmake --preset debug
cmake --build --preset debug
openocd -f interface/stlink.cfg -f target/stm32l4x.cfg \
        -c "program build/debug/power_tmp117.elf verify reset exit"
screen /dev/tty.usbmodem* 115200
```

(`screen`: quit with Ctrl-A then K, then y.) Output, once every 500 ms (one TMP117 conversion cycle):

```
t=2012 ms  Vbus=3.296 V  shunt=120.0 uV  I=1200.0 uA  P=3955.2 uW  T=23.141 C  (n=300)
```

## Caveat: INA219 resolution

With the 0.1 ohm shunt the INA219 resolves 10 uV = 100 uA per count. The TMP117
draws ~3.5 uA standby to ~135 uA converting, so the INA219 reading is
approximate (each line averages every INA219 sample taken in a 500 ms window, i.e. one TMP117 cycle, `n` is the sample count). Use the external meter
as the real measurement and the INA219 as a cross-check / time log.
