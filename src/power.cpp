// =============================================================================
// power.cpp — Power source detection
// See power.h for full algorithm documentation.
// =============================================================================

#include "power.h"
#include "adc.h"

// -----------------------------------------------------------------------------
// Module state
// -----------------------------------------------------------------------------
static float       s_history[POWER_HISTORY_SIZE] = {0};
static uint8_t     s_historyIdx   = 0;
static uint8_t     s_sampleCount  = 0;
static uint32_t    s_lastSampleMs = 0;

static float       s_voltage  = 0.0f;
static uint8_t     s_percent  = 0;
static PowerSource s_source   = POWER_UNKNOWN;

// Debounce: candidate must appear this many consecutive times before accepted
static PowerSource s_pendingCandidate = POWER_UNKNOWN;
static uint8_t     s_pendingCount     = 0;

// Outage tracking — millis() when source became BATTERY (0 = not on battery)
static uint32_t    s_outageStartMs         = 0;
// Duration of the most recently COMPLETED outage — set just before s_outageStartMs
// is cleared, so main.cpp can still read it after the transition is confirmed.
static uint32_t    s_lastOutageDurationMs  = 0;

// -----------------------------------------------------------------------------
// Least-squares slope across the ring buffer
// -----------------------------------------------------------------------------
static float computeSlope() {
    if (s_sampleCount < 2) return 0.0f;

    const uint8_t n = min((uint8_t)POWER_HISTORY_SIZE, s_sampleCount);
    float sumX = 0, sumY = 0, sumXY = 0, sumX2 = 0;

    for (uint8_t i = 0; i < n; i++) {
        uint8_t idx = (s_historyIdx + POWER_HISTORY_SIZE - n + i) % POWER_HISTORY_SIZE;
        float x = (float)i;
        float y = s_history[idx];
        sumX  += x;   sumY  += y;
        sumXY += x * y; sumX2 += x * x;
    }
    float denom = (n * sumX2) - (sumX * sumX);
    if (fabsf(denom) < 1e-6f) return 0.0f;
    return ((n * sumXY) - (sumX * sumY)) / denom;
}

// -----------------------------------------------------------------------------
// Hysteresis classify
//
//  currentState  what we already believe is true
//  voltage       latest calibrated battery terminal voltage
//  slope         rolling trend (Volts per sample)
//
// Returns the candidate source for this sample — NOT yet the confirmed state.
// The caller applies debounce before updating s_source.
// -----------------------------------------------------------------------------
static PowerSource hysteresisClassify(float voltage, float slope,
                                      PowerSource currentState) {
    // --- Unambiguous zones (no hysteresis needed) ----------------------------
    if (voltage >= POWER_THRESH_MAINS_HIGH) return POWER_MAINS;
    if (voltage <  POWER_THRESH_MAINS_LOW)  return POWER_BATTERY;

    // --- Dead-band (MAINS_LOW … MAINS_HIGH): hysteresis + slope --------------
    // Coming from MAINS: stay on mains unless slope is clearly negative
    if (currentState == POWER_MAINS) {
        return (slope <= -POWER_SLOPE_NOISE_FLOOR) ? POWER_BATTERY : POWER_MAINS;
    }

    // Coming from BATTERY or UNKNOWN: need a clearly positive slope to switch
    return (slope >= POWER_SLOPE_NOISE_FLOOR) ? POWER_MAINS : POWER_BATTERY;
}

// -----------------------------------------------------------------------------
// powerInit()
// -----------------------------------------------------------------------------
void powerInit() {
    s_lastSampleMs = millis();

    s_voltage = adcReadBattery();
    s_percent = adcBatteryPercent();

    s_history[s_historyIdx] = s_voltage;
    s_historyIdx  = (s_historyIdx + 1) % POWER_HISTORY_SIZE;
    s_sampleCount = 1;

    // First reading: classify without debounce so display isn't UNKNOWN at boot
    s_source          = hysteresisClassify(s_voltage, 0.0f, POWER_UNKNOWN);
    s_pendingCandidate = POWER_UNKNOWN;
    s_pendingCount    = 0;

    if (s_source == POWER_BATTERY) s_outageStartMs = millis();

    Serial.printf("[PWR] Init  %.2fV  %d%%  → %s  (thresholds: >%.2f=Mains <%.2f=Battery)\n",
                  s_voltage, s_percent, powerSourceLabel(),
                  POWER_THRESH_MAINS_HIGH, POWER_THRESH_MAINS_LOW);
}

// -----------------------------------------------------------------------------
// powerUpdate()
// -----------------------------------------------------------------------------
bool powerUpdate() {
    const uint32_t now = millis();
    if (now - s_lastSampleMs < POWER_SAMPLE_MS) return false;
    s_lastSampleMs = now;

    // --- Sample --------------------------------------------------------------
    s_voltage = adcReadBattery();
    s_percent = adcBatteryPercent();

    s_history[s_historyIdx] = s_voltage;
    s_historyIdx = (s_historyIdx + 1) % POWER_HISTORY_SIZE;
    if (s_sampleCount < POWER_HISTORY_SIZE) s_sampleCount++;

    float slope = computeSlope();
    PowerSource candidate = hysteresisClassify(s_voltage, slope, s_source);

    // --- Debounce -----------------------------------------------------------
    if (candidate == s_source) {
        // Back to confirmed state — reset pending counter
        if (s_pendingCount > 0) {
            Serial.printf("[PWR] Debounce reset (candidate %d reverted)  %.2fV\n",
                          (int)s_pendingCandidate, s_voltage);
        }
        s_pendingCandidate = POWER_UNKNOWN;
        s_pendingCount     = 0;

        Serial.printf("[PWR] %.2fV  %d%%  slope=%.4f  → %s (stable)\n",
                      s_voltage, s_percent, slope, powerSourceLabel());
        return false;
    }

    // Candidate differs from confirmed state
    if (candidate == s_pendingCandidate) {
        s_pendingCount++;
    } else {
        // New candidate — start fresh counter
        s_pendingCandidate = candidate;
        s_pendingCount     = 1;
    }

    Serial.printf("[PWR] %.2fV  %d%%  slope=%.4f  → candidate=%s  [%d/%d]\n",
                  s_voltage, s_percent, slope,
                  (candidate == POWER_MAINS) ? "Mains" : "Battery",
                  s_pendingCount, POWER_DEBOUNCE_COUNT);

    // --- Accept state change after DEBOUNCE_COUNT consecutive agreements -----
    if (s_pendingCount < POWER_DEBOUNCE_COUNT) return false;

    // Confirmed transition
    PowerSource prev = s_source;
    s_source          = s_pendingCandidate;
    s_pendingCandidate = POWER_UNKNOWN;
    s_pendingCount    = 0;

    // Outage tracking
    if (s_source == POWER_BATTERY) {
        s_outageStartMs        = millis();
        s_lastOutageDurationMs = 0;          // fresh outage, reset last-completed
    } else {
        // Save duration BEFORE clearing — main.cpp reads this in handlePowerEvent()
        if (s_outageStartMs > 0) {
            s_lastOutageDurationMs = millis() - s_outageStartMs;
            Serial.printf("[PWR] Outage ended — lasted %lums\n", s_lastOutageDurationMs);
        }
        s_outageStartMs = 0;
    }

    Serial.printf("[PWR] *** STATE CONFIRMED: %s → %s ***  %.2fV\n",
                  (prev == POWER_MAINS) ? "Mains" :
                  (prev == POWER_BATTERY) ? "Battery" : "Unknown",
                  powerSourceLabel(), s_voltage);
    return true;
}

// -----------------------------------------------------------------------------
// Public accessors
// -----------------------------------------------------------------------------
PowerSource powerGetSource()  { return s_source;  }
float       powerGetVoltage() { return s_voltage; }
uint8_t     powerGetPercent() { return s_percent; }

uint32_t powerGetOutageDurationMs() {
    if (s_source != POWER_BATTERY || s_outageStartMs == 0) return 0;
    return millis() - s_outageStartMs;
}

uint32_t powerGetLastOutageDurationMs() {
    return s_lastOutageDurationMs;
}

const char* powerSourceLabel() {
    switch (s_source) {
        case POWER_MAINS:   return "Mains";
        case POWER_BATTERY: return "Battery";
        default:            return "Unknown";
    }
}
