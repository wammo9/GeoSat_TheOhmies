#ifndef I2C_H
#define I2C_H

#include <stdint.h>

/* I2C1 master, 400 kHz. All calls block with a timeout; 0 = OK, <0 = error. */
void i2c_init(void);

/* Optional second bus (I2C3: SCL PA7/A6, SDA PB4/D12). Every i2c_* call below
 * goes to the selected bus; the default is I2C1, so existing code is unchanged. */
typedef enum { I2C_BUS_1, I2C_BUS_3 } i2c_bus_t;
void i2c3_init(void);
void i2c_select(i2c_bus_t bus);
int  i2c_probe(uint8_t addr7);
int  i2c_read_regs(uint8_t addr7, uint8_t reg, uint8_t *buf, uint16_t len);
int  i2c_write_regs(uint8_t addr7, uint8_t reg, const uint8_t *buf, uint16_t len);
/* Plain write with no register byte (e.g. u-blox message stream). len 1..255. */
int  i2c_write_raw(uint8_t addr7, const uint8_t *buf, uint16_t len);

#endif
