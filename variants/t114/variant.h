// Pin map for the Heltec Mesh Node T114 (nRF52840 + SX1262 + 1.14in ST7789 TFT), used by the
// XRP Ticker display firmware. Arduino pin N is GPIO P0.N for N < 32 and P1.(N-32) above.
// Pin numbers are from Heltec's published schematic and the Meshtastic board definition.
#ifndef XRPT_VARIANT_T114_H
#define XRPT_VARIANT_T114_H

#define VARIANT_MCK (64000000ul)
#define USE_LFXO  // 32 kHz crystal fitted

#include "WVariant.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PINS_COUNT (48)
#define NUM_DIGITAL_PINS (48)
#define NUM_ANALOG_INPUTS (1)
#define NUM_ANALOG_OUTPUTS (0)

// Green LED, lit when low.
#define PIN_LED1 (32 + 3)
#define LED_BUILTIN PIN_LED1
#define LED_BLUE PIN_LED1
#define LED_RED PIN_LED1
#define LED_STATE_ON 0

// User button (the reset button is separate).
#define PIN_BUTTON1 (32 + 10)

// Battery sense on AIN2 (P0.04) behind a divider; P0.06 high enables it.
#define PIN_A0 (4)
static const uint8_t A0 = PIN_A0;
#define ADC_RESOLUTION 14
#define PIN_VBAT_CTRL (6)

// UART on the expansion header (GPS footprint).
#define PIN_SERIAL1_RX (32 + 5)
#define PIN_SERIAL1_TX (32 + 7)

// SPI: the SX1262 LoRa radio.
#define SPI_INTERFACES_COUNT 2
#define PIN_SPI_MISO (23)
#define PIN_SPI_MOSI (22)
#define PIN_SPI_SCK (19)
static const uint8_t SS = 24;
static const uint8_t MOSI = PIN_SPI_MOSI;
static const uint8_t MISO = PIN_SPI_MISO;
static const uint8_t SCK = PIN_SPI_SCK;

// SPI1: the TFT (write only). Pin 48 maps to "not connected" in g_ADigitalPinMap.
#define PIN_SPI1_MISO (48)
#define PIN_SPI1_MOSI (32 + 9)
#define PIN_SPI1_SCK (32 + 8)

// I2C on the header.
#define WIRE_INTERFACES_COUNT 1
#define PIN_WIRE_SDA (16)
#define PIN_WIRE_SCL (13)

// SX1262
#define LORA_CS (24)
#define LORA_DIO1 (20)
#define LORA_BUSY (17)
#define LORA_RESET (25)

// ST7789 TFT, 135 x 240
#define TFT_CS (11)
#define TFT_DC (12)
#define TFT_RST (2)
#define TFT_POWER (3)      // low = display powered
#define TFT_BACKLIGHT (15) // low = backlight on

// Two WS2812 LEDs on P0.14 (not used yet).
#define PIN_NEOPIXEL (14)

// Peripheral power rail for the header and GPS (left off).
#define PIN_VEXT (21)

// QSPI flash
#define PIN_QSPI_SCK (32 + 14)
#define PIN_QSPI_CS (32 + 15)
#define PIN_QSPI_IO0 (32 + 12)
#define PIN_QSPI_IO1 (32 + 13)
#define PIN_QSPI_IO2 (7)
#define PIN_QSPI_IO3 (5)
#define EXTERNAL_FLASH_DEVICES MX25R1635F
#define EXTERNAL_FLASH_USE_QSPI

#ifdef __cplusplus
}
#endif

#endif
