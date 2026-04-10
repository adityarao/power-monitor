#pragma once
// =============================================================================
// adc.h — Calibrated ADC for ESP32 (esp_adc_cal API)
//
// Wraps the ESP-IDF esp_adc_cal_characterize / esp_adc_cal_raw_to_voltage
// functions so the rest of the codebase never sees raw 12-bit ADC values.
//
// The ESP32 ADC is non-linear, especially above ~2.5 V with 11 dB attenuation.
// esp_adc_cal corrects this using factory-burned eFuse calibration values when
// available, falling back to a default Vref of 1100 mV otherwise.
//
// Usage:
//   #include "adc.h"
//   adcInit();                        // call once in setup()
//   float v = adcReadVoltage(PIN_VBAT_ADC, 32);  // averaged over 32 samples
//   float vbat = adcReadBattery();    // convenience: applies 1:2 divider
// =============================================================================

#include <Arduino.h>
#include <esp_adc_cal.h>     // ESP-IDF calibration API (bundled with arduino-esp32)
#include <driver/adc.h>      // ADC channel / attenuation enums

// -----------------------------------------------------------------------------
// Configuration
// -----------------------------------------------------------------------------

// 11 dB attenuation → full-scale input range ~0–3.9 V (best for LiPo reading)
#define ADC_ATTEN       ADC_ATTEN_DB_12    // use ADC_ATTEN_DB_11 on older IDF
#define ADC_RESOLUTION  ADC_WIDTH_BIT_12   // 12-bit = 0..4095

// Default Vref (mV) used when eFuse calibration is absent.
// You can measure your board's actual Vref with a multimeter and update this.
#define ADC_DEFAULT_VREF_MV  1100

// The TTGO T-Display routes VBAT through a 100k/100k resistor divider to ADC.
// Actual battery voltage = ADC voltage × divider ratio.
#define ADC_VBAT_DIVIDER_RATIO  2.0f

// -----------------------------------------------------------------------------
// Public API
// -----------------------------------------------------------------------------

/**
 * @brief  Initialise ADC1 with calibration characteristics.
 *         Call once in setup() before any adcRead* calls.
 */
void adcInit();

/**
 * @brief  Read a GPIO pin (must be on ADC1) and return calibrated voltage in V.
 * @param  pin      Arduino GPIO number (e.g. PIN_VBAT_ADC = 34)
 * @param  samples  Number of raw readings to average (default 16)
 * @return Voltage in Volts, e.g. 2.05
 */
float adcReadVoltage(uint8_t pin, uint8_t samples = 16);

/**
 * @brief  Convenience wrapper: reads PIN_VBAT_ADC and applies the onboard
 *         voltage divider ratio to return the actual LiPo terminal voltage.
 * @return Battery voltage in Volts, e.g. 4.05
 */
float adcReadBattery();

/**
 * @brief  Estimate battery percentage from LiPo terminal voltage (simple
 *         linear approximation between 3.3 V and 4.2 V).
 * @return 0–100 (clamped)
 */
uint8_t adcBatteryPercent();

/**
 * @brief  Return the calibration source used (for diagnostics).
 *         Possible values: "eFuse Two Point", "eFuse Vref", "Default Vref"
 */
const char* adcCalibrationSource();
