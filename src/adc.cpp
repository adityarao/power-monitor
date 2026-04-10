// =============================================================================
// adc.cpp — Calibrated ADC implementation
// See include/adc.h for API documentation.
// =============================================================================

#include "adc.h"
#include "pins.h"
#include <Arduino.h>
#include <esp_adc_cal.h>
#include <driver/adc.h>

// -----------------------------------------------------------------------------
// Module state
// -----------------------------------------------------------------------------
static esp_adc_cal_characteristics_t s_adcChars;
static bool     s_initialised      = false;
static const char* s_calSource     = "Not initialised";

// Map Arduino GPIO numbers on ADC1 to their esp-idf adc1_channel_t equivalents.
// Only ADC1 channels are safe to use when WiFi is active (ADC2 is shared).
static adc1_channel_t gpioToAdc1Channel(uint8_t pin) {
    switch (pin) {
        case 36: return ADC1_CHANNEL_0;
        case 37: return ADC1_CHANNEL_1;
        case 38: return ADC1_CHANNEL_2;
        case 39: return ADC1_CHANNEL_3;
        case 32: return ADC1_CHANNEL_4;
        case 33: return ADC1_CHANNEL_5;
        case 34: return ADC1_CHANNEL_6;   // PIN_VBAT_ADC
        case 35: return ADC1_CHANNEL_7;
        default:
            Serial.printf("[ADC] WARNING: GPIO %d is not an ADC1 pin!\n", pin);
            return ADC1_CHANNEL_6;  // safe fallback
    }
}

// -----------------------------------------------------------------------------
// adcInit()
// -----------------------------------------------------------------------------
void adcInit() {
    // Set resolution globally for analogRead() compatibility
    analogReadResolution(12);
    analogSetAttenuation(ADC_11db);   // 0–3.9 V input range

    // Also configure ADC1 via IDF API (required for esp_adc_cal to work)
    adc1_config_width(ADC_RESOLUTION);
    adc1_config_channel_atten(gpioToAdc1Channel(PIN_VBAT_ADC), ADC_ATTEN);

    // Characterise ADC — uses eFuse calibration if burned, otherwise default Vref
    esp_adc_cal_value_t calType = esp_adc_cal_characterize(
        ADC_UNIT_1,
        ADC_ATTEN,
        ADC_RESOLUTION,
        ADC_DEFAULT_VREF_MV,
        &s_adcChars
    );

    switch (calType) {
        case ESP_ADC_CAL_VAL_EFUSE_TP:
            s_calSource = "eFuse Two Point";  break;
        case ESP_ADC_CAL_VAL_EFUSE_VREF:
            s_calSource = "eFuse Vref";       break;
        default:
            s_calSource = "Default Vref";     break;
    }

    s_initialised = true;
    Serial.printf("[ADC] Initialised. Calibration: %s\n", s_calSource);
}

// -----------------------------------------------------------------------------
// adcReadVoltage()
// -----------------------------------------------------------------------------
float adcReadVoltage(uint8_t pin, uint8_t samples) {
    if (!s_initialised) {
        Serial.println("[ADC] ERROR: adcInit() not called.");
        return 0.0f;
    }

    adc1_channel_t ch = gpioToAdc1Channel(pin);

    // Accumulate raw samples using IDF API for accuracy
    uint32_t sum = 0;
    for (uint8_t i = 0; i < samples; i++) {
        sum += adc1_get_raw(ch);
        delayMicroseconds(100);
    }
    uint32_t raw = sum / samples;

    // Convert raw → millivolts using calibration curve
    uint32_t mV = esp_adc_cal_raw_to_voltage(raw, &s_adcChars);

    return static_cast<float>(mV) / 1000.0f;   // mV → V
}

// -----------------------------------------------------------------------------
// adcReadBattery()
// -----------------------------------------------------------------------------
float adcReadBattery() {
    float adcV = adcReadVoltage(PIN_VBAT_ADC, 32);
    return adcV * ADC_VBAT_DIVIDER_RATIO;
}

// -----------------------------------------------------------------------------
// adcBatteryPercent()
// LiPo discharge curve approximation (linear 3.3V–4.2V = 0%–100%)
// For a more accurate curve, replace with a lookup table.
// -----------------------------------------------------------------------------
uint8_t adcBatteryPercent() {
    const float VMIN = 3.3f;
    const float VMAX = 4.2f;

    float v = adcReadBattery();
    if (v <= VMIN) return 0;
    if (v >= VMAX) return 100;

    return static_cast<uint8_t>(((v - VMIN) / (VMAX - VMIN)) * 100.0f);
}

// -----------------------------------------------------------------------------
// adcCalibrationSource()
// -----------------------------------------------------------------------------
const char* adcCalibrationSource() {
    return s_calSource;
}
