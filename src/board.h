// Board layer: Heltec WiFi LoRa 32 V3 (ESP32-S3, 8 MB flash, CP2102 on UART0)
// and V4 (same pins, native USB, 16 MB flash, LoRa front end, see below).
#pragma once

#ifdef XRPT_BOARD_V4
#define BOARD_NAME      "heltec_v4"
// LoRa front end (GC1109 on V4.2, KCT8103L on V4.3). DIO2 still switches TX/RX.
#define PIN_FEM_POWER   7    // HIGH = front-end LDO on
#define PIN_FEM_CSD     2    // HIGH = front end enabled
#define PIN_FEM_CPS     46   // V4.2: HIGH = PA on in TX
#define PIN_FEM_CTX     5    // V4.3: LOW = receive through the LNA
#define FEM_GAIN_DB     11   // approx. PA gain at low input power
#else
#define BOARD_NAME      "heltec_v3"
#endif
#define PIN_OLED_SDA    17
#define PIN_OLED_SCL    18
#define PIN_OLED_RST    21
#define PIN_VEXT        36   // LOW = peripheral power on
#define PIN_BUTTON      0    // PRG, active low
#define PIN_LED         35
#define OLED_I2C_ADDR   0x3C
// Battery: VBAT through a divider to GPIO1, divider switched by GPIO37. The enable level
// differs between board revisions (V3.0/3.1 LOW, V3.2 and V4 HIGH), so battery.cpp tries both.
#define PIN_VBAT_ADC    1
#define PIN_VBAT_CTRL   37
#define VBAT_DIVIDER    (4.9f * 1.045f)
