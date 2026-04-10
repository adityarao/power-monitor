#pragma once
// =============================================================================
// power.h — Power source detection (hysteresis + debounce + trend)
//
// Three-layer defence against false transitions:
//
//  Layer 1 — Hysteresis thresholds
//    > POWER_THRESH_MAINS_HIGH (4.50 V) → unambiguously MAINS
//    < POWER_THRESH_MAINS_LOW  (4.30 V) → unambiguously BATTERY
//    Between the two            → dead-band, resolved by layer 2
//
//    Why these values: on TTGO T-Display revisions that route VIN (USB 5 V)
//    through the 100k/100k divider, GPIO 34 reads ~5 V on USB and ≤4.2 V on
//    battery. 4.50 V sits comfortably between the two regimes. A pure-VBAT
//    board will read at most 4.2 V on battery and slightly higher on the
//    charging rail — still well below 4.50 V — so the threshold holds.
//
//    Hysteresis: to LEAVE the MAINS state you must DROP BELOW 4.30 V.
//    To ENTER the MAINS state you must RISE ABOVE 4.50 V.
//    This prevents oscillation when voltage sits near either boundary.
//
//  Layer 2 — Rolling voltage trend (dead-band resolver)
//    Least-squares slope over last POWER_HISTORY_SIZE samples.
//    Positive slope → rising → mains / charging.
//    Negative / flat → falling → battery.
//    Only used when voltage is in the 4.30–4.50 V dead-band.
//
//  Layer 3 — Consecutive-sample debounce
//    A candidate state must be stable for POWER_DEBOUNCE_COUNT consecutive
//    samples (each POWER_SAMPLE_MS apart) before the confirmed state changes.
//    At 5 s × 3 = 15 seconds of agreement required.
//    One ADC spike or a brief dip cannot trigger a state change or alert.
//
// Outage tracking: power.cpp records the millis() timestamp when source
// changes to BATTERY, exposed via powerGetOutageDurationMs(). main.cpp uses
// this for the extended-alert check; telegram.cpp uses it for status replies.
// =============================================================================

#include <Arduino.h>

// -----------------------------------------------------------------------------
// Tuneable thresholds (Volts)
// -----------------------------------------------------------------------------
#define POWER_THRESH_MAINS_HIGH   4.50f   // above → definitely mains
#define POWER_THRESH_MAINS_LOW    4.30f   // below → definitely battery
// Dead-band: MAINS_LOW to MAINS_HIGH — slope + hysteresis decide

// Minimum slope magnitude to count as "clearly rising / clearly falling"
// Units: Volts per sample interval. Adjust if noisy readings cause flapping.
#define POWER_SLOPE_NOISE_FLOOR   0.003f

// Ring buffer size and sample interval (same as before)
#define POWER_HISTORY_SIZE   10
#define POWER_SAMPLE_MS    5000

// Number of consecutive samples that must agree before confirming a state change
#define POWER_DEBOUNCE_COUNT  3    // 3 × 5 s = 15 s of stability required

typedef enum {
    POWER_MAINS,      // USB / wall power confirmed
    POWER_BATTERY,    // Running on battery confirmed
    POWER_UNKNOWN     // Not enough data (first few samples after boot)
} PowerSource;

// -----------------------------------------------------------------------------
// Public API
// -----------------------------------------------------------------------------

/** Call once in setup() after adcInit(). */
void powerInit();

/**
 * Call every loop() tick. Samples ADC at POWER_SAMPLE_MS intervals.
 * Returns true only when the CONFIRMED state changes (after debounce).
 */
bool powerUpdate();

PowerSource powerGetSource();
float       powerGetVoltage();
uint8_t     powerGetPercent();

/**
 * Milliseconds since the current battery outage started.
 * Returns 0 when on mains or state is unknown.
 * Used by main.cpp (extended alert) and telegram.cpp (status reply).
 */
uint32_t powerGetOutageDurationMs();

/**
 * Duration in ms of the most recently COMPLETED outage (i.e. the outage that
 * just ended when mains was restored). Saved by power.cpp before clearing the
 * outage start timestamp, so main.cpp can safely read it inside handlePowerEvent()
 * after the state transition has already been confirmed.
 * Returns 0 if no outage has completed yet this session.
 */
uint32_t powerGetLastOutageDurationMs();

const char* powerSourceLabel();
