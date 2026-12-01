cmake_minimum_required(VERSION 3.22)

project(geosat_fw C ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Dev board = STM32L432xx (NUCLEO-L432KC). Flight board = STM32L433xx.
# Same core, 256K flash / 64K RAM, so only the define + startup file change.
set(MCU_DEVICE "STM32L432xx" CACHE STRING "STM32L432xx or STM32L433xx")
set_property(CACHE MCU_DEVICE PROPERTY STRINGS STM32L432xx STM32L433xx)
string(TOLOWER ${MCU_DEVICE} MCU_DEVICE_LC)

include(cmake/deps.cmake)

set(LINKER_SCRIPT ${CMAKE_SOURCE_DIR}/linker/stm32l43x_flash.ld)

# ---------------------------------------------------------------------------
# Common include paths / defines for everything
# ---------------------------------------------------------------------------
# GPS transport for the SAM-M10Q: ON = I2C (default), OFF = USART1
option(GPS_LINK_I2C "Read the SAM-M10Q over I2C instead of USART1" ON)
if(GPS_LINK_I2C)
  set(GPS_LINK_I2C_VAL 1)
else()
  set(GPS_LINK_I2C_VAL 0)
endif()

# ADXL355 transport: ON = I2C on the shared sensor bus (default), OFF = SPI1
option(ADXL355_LINK_I2C "Read the ADXL355 over I2C instead of SPI1" ON)
if(ADXL355_LINK_I2C)
  set(ADXL355_LINK_I2C_VAL 1)
else()
  set(ADXL355_LINK_I2C_VAL 0)
endif()

add_library(fw_config INTERFACE)
target_compile_definitions(fw_config INTERFACE ${MCU_DEVICE} GPS_LINK_I2C=${GPS_LINK_I2C_VAL}
  ADXL355_LINK_I2C=${ADXL355_LINK_I2C_VAL})
target_include_directories(fw_config INTERFACE
  ${cmsis_core_SOURCE_DIR}/Include
  ${cmsis_device_l4_SOURCE_DIR}/Include
  ${stm32l4_ll_SOURCE_DIR}/Inc
  ${lsm6dsox_pid_SOURCE_DIR}
  ${lis3mdl_pid_SOURCE_DIR}
  ${minmea_SOURCE_DIR}
  ${CMAKE_SOURCE_DIR}/src
  ${CMAKE_SOURCE_DIR}/src/platform
  ${CMAKE_SOURCE_DIR}/src/drivers)

# OBJECT libraries (not STATIC) so strong IRQ handlers like USART1_IRQHandler
# always override the weak aliases in the startup file.

# Startup, clock, timing, debug UART. Enough for blink.
add_library(platform OBJECT
  ${cmsis_device_l4_SOURCE_DIR}/Source/Templates/gcc/startup_${MCU_DEVICE_LC}.s
  ${cmsis_device_l4_SOURCE_DIR}/Source/Templates/system_stm32l4xx.c
  src/platform/clock.c
  src/platform/tick.c
  src/platform/debug_uart.c
  src/platform/syscalls.c)
target_link_libraries(platform PUBLIC fw_config)

# Peripherals + sensor drivers for the full firmware
add_library(peripherals OBJECT
  src/platform/i2c.c
  src/platform/spi.c
  src/platform/adc.c
  src/platform/gps_uart.c
  src/drivers/imu.c
  src/drivers/ina219.c
  src/drivers/tmp117.c
  src/drivers/rm3100.c
  src/drivers/adxl355.c
  src/drivers/ubx.c
  src/drivers/gps_link.c
  src/drivers/gps.c)
target_link_libraries(peripherals PUBLIC fw_config)

set(FW_WARNINGS -Wall -Wextra -Wshadow -Wno-unused-parameter)
target_compile_options(platform    PRIVATE ${FW_WARNINGS})
target_compile_options(peripherals PRIVATE ${FW_WARNINGS})

# Third-party code, built without our warning flags
add_library(thirdparty OBJECT
  ${lsm6dsox_pid_SOURCE_DIR}/lsm6dsox_reg.c
  ${lis3mdl_pid_SOURCE_DIR}/lis3mdl_reg.c
  ${minmea_SOURCE_DIR}/minmea.c)
target_link_libraries(thirdparty PUBLIC fw_config)
# newlib has no timegm(); minmea's README suggests this substitution
set_source_files_properties(${minmea_SOURCE_DIR}/minmea.c
  PROPERTIES COMPILE_DEFINITIONS "timegm=mktime")

# ---------------------------------------------------------------------------
# Firmware images
# ---------------------------------------------------------------------------
function(add_firmware name)
  add_executable(${name} ${ARGN})
  set_target_properties(${name} PROPERTIES SUFFIX ".elf")
  target_compile_options(${name} PRIVATE ${FW_WARNINGS})
  target_link_options(${name} PRIVATE
    -T${LINKER_SCRIPT}
    -Wl,-Map=$<TARGET_FILE_DIR:${name}>/${name}.map,--cref
    -Wl,--print-memory-usage)
  set_target_properties(${name} PROPERTIES LINK_DEPENDS ${LINKER_SCRIPT})
  add_custom_command(TARGET ${name} POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:${name}> $<TARGET_FILE_DIR:${name}>/${name}.bin
    COMMAND ${CMAKE_OBJCOPY} -O ihex   $<TARGET_FILE:${name}> $<TARGET_FILE_DIR:${name}>/${name}.hex
    COMMAND ${CMAKE_SIZE} $<TARGET_FILE:${name}>
    VERBATIM)
endfunction()

# Step 1: toolchain / flashing / clock / printf sanity check
add_firmware(blink src/app/blink.c)
target_link_libraries(blink PRIVATE platform)

# Step 2: the ported sensor firmware
add_firmware(geosat_fw src/app/main.c)
target_link_libraries(geosat_fw PRIVATE platform peripherals thirdparty)

# Step 3: hardware-in-the-loop test image, driven by the Python scripts in hil/
add_firmware(geosat_hil src/app/hil.c src/app/hil_proto.c)
target_link_libraries(geosat_hil PRIVATE platform peripherals thirdparty)

# Power measurement (src/app/power/): one image per sensor under test
add_firmware(power_tmp117 src/app/power/power_tmp117.c)
target_link_libraries(power_tmp117 PRIVATE platform peripherals thirdparty)

add_firmware(power_rm3100 src/app/power/power_rm3100.c)
target_link_libraries(power_rm3100 PRIVATE platform peripherals thirdparty)

add_firmware(power_adxl355 src/app/power/power_adxl355.c)
target_link_libraries(power_adxl355 PRIVATE platform peripherals thirdparty)

add_firmware(power_samm10q src/app/power/power_samm10q.c)
target_link_libraries(power_samm10q PRIVATE platform peripherals thirdparty)

# Compare two ADXL355s at once: EVAL board on SPI vs Rev3 PCB on I2C
add_firmware(accel_compare src/app/compare/accel_compare.c)
target_link_libraries(accel_compare PRIVATE platform peripherals thirdparty)

# Streams both ADXL355s as raw counts for src/app/compare/compare_accel.py
add_firmware(accel_compare_log src/app/compare/accel_compare_log.c)
target_link_libraries(accel_compare_log PRIVATE platform peripherals thirdparty)
