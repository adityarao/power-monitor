#pragma once
// =============================================================================
// time_manager.h — NTP time sync with Preferences-backed fallback
//
// Strategy:
//   1. On first WiFi connect, attempt NTP sync (up to NTP_MAX_ATTEMPTS tries,
//      NTP_RETRY_MS apart). Show status on Serial.
//   2. On success, store epoch + millis() snapshot to NVS ("time" namespace)
//      so a reboot without WiFi can restore approximate time.
//   3. Resync via NTP every NTP_RESYNC_INTERVAL_MS (8 hours).
//   4. Also save to NVS every NTP_SAVE_INTERVAL_MS (5 minutes) so the stored
//      time stays fresh even without a full NTP resync.
//   5. If NTP is unreachable after all attempts, restore from NVS and advance
//      the RTC from there using elapsed millis(). Accuracy: ±few seconds per
//      hour of ESP32 crystal drift — acceptable for power-event timestamps.
//
// Time is always expressed in the timezone set in app_config (POSIX TZ string).
// =============================================================================

#include <Arduino.h>
#include <time.h>

#define NTP_SERVER_1          "pool.ntp.org"
#define NTP_SERVER_2          "time.google.com"
#define NTP_SERVER_3          "time.cloudflare.com"
#define NTP_MAX_ATTEMPTS       8           // attempts per sync session
#define NTP_RETRY_MS        1500           // ms between attempts
#define NTP_RESYNC_INTERVAL_MS  (8UL * 3600UL * 1000UL)   // 8 hours
#define NTP_SAVE_INTERVAL_MS    (5UL *   60UL * 1000UL)   // 5 minutes

typedef enum {
    TIME_ST_UNKNOWN,       // no time at all (fresh boot, no NVS backup)
    TIME_ST_NVS_RESTORED,  // running from NVS backup — approximate
    TIME_ST_SYNCED,        // NTP sync succeeded — authoritative
    TIME_ST_SYNCING,       // NTP sync in progress (non-blocking)
    TIME_ST_SYNC_FAILED    // last NTP attempt failed — fell back
} TimeState;

// -----------------------------------------------------------------------------
// Public API
// -----------------------------------------------------------------------------

/**
 * @brief Call once in setup() after configLoad().
 *        Applies the POSIX timezone from app_config.
 *        Attempts to restore time from NVS (does not need WiFi).
 */
void timeInit();

/**
 * @brief Call every loop() tick.
 *        Initiates/monitors NTP sync, saves to NVS periodically.
 *        Pass true when WiFi just became available to trigger immediate sync.
 * @return true if time state changed (caller may want to update display).
 */
bool timeUpdate(bool wifiJustConnected = false);

/** Request an NTP sync at the next timeUpdate() tick. */
void timeRequestSync();

TimeState   timeGetState();
bool        timeIsValid();   // true for SYNCED or NVS_RESTORED

/**
 * @brief Current local time as "HH:MM:SS" or "--:--:--" if unknown.
 *        Uses the POSIX timezone applied in timeInit().
 */
String timeGetFormatted();

/** Current local date as "DD MMM YYYY" or "" if unknown. */
String timeGetDateFormatted();

/** Unix epoch in UTC, or 0 if unknown. */
time_t timeGetEpoch();
