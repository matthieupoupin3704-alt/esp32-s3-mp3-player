#include "i2c.h"
#include <Wire.h>

void i2c_init() {
    Wire.begin(I2C_SDA, I2C_SCL);
    Wire.setClock(I2C_FREQ);
}
