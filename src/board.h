// Board layer: Heltec WiFi LoRa 32 V3 (ESP32-S3, 8 MB flash, CP2102 on UART0).
// Other boards would add their own block here; v2 supports this one only.
#pragma once

#define BOARD_NAME      "heltec_v3"
#define PIN_OLED_SDA    17
#define PIN_OLED_SCL    18
#define PIN_OLED_RST    21
#define PIN_VEXT        36   // LOW = peripheral power on
#define PIN_BUTTON      0    // PRG, active low
#define PIN_LED         35
#define OLED_I2C_ADDR   0x3C
