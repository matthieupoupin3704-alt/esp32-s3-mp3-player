#pragma once

#include <cstdint>

static constexpr uint32_t I2C_FREQ = 400000;  // 400kHz for the DRV2605 haptic driver
static constexpr int I2C_SDA = 9;       // GPIO9 (SDA) for the ESP32-S3
static constexpr int I2C_SCL = 13;      // GPIO13 (SCL) for the ESP32-S3

void i2c_init();
