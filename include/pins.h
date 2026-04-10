#pragma once
// =============================================================================
// pins.h — GPIO pin definitions for LILYGO TTGO T-Display (ESP32-WROOM)
//
// All hardware assignments live here. Import this header in any translation
// unit that needs pin numbers. Never scatter magic numbers through the source.
// =============================================================================

// -----------------------------------------------------------------------------
// TFT Display — ST7789 via SPI (ribbon cable)
// These MUST match the -D TFT_* flags in platformio.ini (TFT_eSPI reads both).
// -----------------------------------------------------------------------------
#define PIN_TFT_MOSI   19   // SPI Master Out — display data in
#define PIN_TFT_SCLK   18   // SPI Clock
#define PIN_TFT_CS      5   // Chip Select (active LOW)
#define PIN_TFT_DC     16   // Data/Command select
#define PIN_TFT_RST    23   // Hardware reset (active LOW)
#define PIN_TFT_BL      4   // Backlight PWM (HIGH = on)

// TFT display resolution
#define TFT_NATIVE_W  135
#define TFT_NATIVE_H  240

// -----------------------------------------------------------------------------
// Onboard Buttons
// Both are active-LOW (pulled up internally via INPUT_PULLUP).
// BOOT (GPIO 0) is also used by the bootloader — avoid holding it LOW at boot.
// -----------------------------------------------------------------------------
#define PIN_BTN_BOOT    0   // Left button  — BOOT / GPIO0
#define PIN_BTN_USER   35   // Right button — user-programmable (input only)

// -----------------------------------------------------------------------------
// Battery / ADC
// The onboard voltage divider routes VBAT through a 100k/100k divider to ADC.
// Read with analogRead(PIN_VBAT_ADC) and multiply by 2 × (3.3 / 4095).
// -----------------------------------------------------------------------------
#define PIN_VBAT_ADC   34   // ADC1_CH6 — input only, no pullup/pulldown

// -----------------------------------------------------------------------------
// I2C bus (shared / free for external sensors)
// These are the ESP32 defaults; change if your wiring differs.
// -----------------------------------------------------------------------------
#define PIN_I2C_SDA    21
#define PIN_I2C_SCL    22

// -----------------------------------------------------------------------------
// UART (Serial1 — free for external modules, GPS, etc.)
// Serial0 is always USB-UART via CP2102/CH9102 on GPIO1/3.
// -----------------------------------------------------------------------------
#define PIN_UART1_TX   17
#define PIN_UART1_RX   39   // Input only

// -----------------------------------------------------------------------------
// Free GPIO — available for general use, sensors, relays, etc.
// (Not exhaustive — consult the board schematic for full availability)
// -----------------------------------------------------------------------------
// GPIO 25, 26, 27, 32, 33 — general-purpose bidirectional
// GPIO 34, 35, 36, 39     — input-only ADC pins (no internal pullup)
