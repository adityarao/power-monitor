// =============================================================================
// time_manager.cpp — NTP sync + NVS fallback
// =============================================================================

#include "time_manager.h"
#include "app_config.h"
#include <Preferences.h>

#define NVS_NS_TIME "pwrup_time"

// -----------------------------------------------------------------------------
// Module state
// -----------------------------------------------------------------------------
static Preferences s_prefs;
static TimeState   s_state        = TIME_ST_UNKNOWN;
static TimeState   s_lastState    = TIME_ST_UNKNOWN;

static bool        s_syncPending  = false;  // set true to trigger NTP sync
static uint8_t     s_syncAttempt  = 0;      // current attempt counter
static uint32_t    s_syncStartMs  = 0;      // when current attempt began
static uint32_t    s_lastSyncMs   = 0;      // millis() of last successful NTP sync
static uint32_t    s_lastSaveMs   = 0;      // millis() of last NVS write

// -----------------------------------------------------------------------------
// NVS helpers
// -----------------------------------------------------------------------------
static void nvsSaveTime(time_t epoch) {
    s_prefs.begin(NVS_NS_TIME, false);
    s_prefs.putULong("epoch",     (unsigned long)epoch);
    s_prefs.putULong("savedAtMs", (unsigned long)millis());
    s_prefs.end();
    Serial.printf("[TIME] NVS saved epoch %lu\n", (unsigned long)epoch);
}

static bool nvsRestoreTime() {
    s_prefs.begin(NVS_NS_TIME, true);
    unsigned long savedEpoch = s_prefs.getULong("epoch",     0);
    unsigned long savedAtMs  = s_prefs.getULong("savedAtMs", 0);
    s_prefs.end();

    if (savedEpoch == 0) return false;

    // Advance by however many seconds have passed since the save
    // (ESP32 RTC keeps running while powered; only loses time on hard power loss)
    uint32_t elapsedSec = (millis() - savedAtMs) / 1000;
    time_t restored = (time_t)(savedEpoch + elapsedSec);

    struct timeval tv = { .tv_sec = restored, .tv_usec = 0 };
    settimeofday(&tv, nullptr);

    Serial.printf("[TIME] NVS restored: epoch=%lu + %us elapsed\n",
                  savedEpoch, elapsedSec);
    return true;
}

// -----------------------------------------------------------------------------
// NTP sync (non-blocking state machine)
// Returns true when sync completes (success or exhausted attempts)
// -----------------------------------------------------------------------------
static bool runSyncStep() {
    const uint32_t now = millis();

    // Waiting between attempts
    if (s_syncAttempt > 0 && (now - s_syncStartMs) < NTP_RETRY_MS) {
        return false;  // still waiting
    }

    if (s_syncAttempt == 0) {
        // First attempt — kick off NTP
        Serial.println("[TIME] Starting NTP sync...");
        configTime(0, 0, NTP_SERVER_1, NTP_SERVER_2, NTP_SERVER_3);
        setenv("TZ", configGetTimezone(), 1);
        tzset();
    }

    s_syncStartMs = now;
    s_syncAttempt++;

    struct tm timeinfo;
    if (getLocalTime(&timeinfo, 200)) {
        // Got valid time
        time_t epoch = mktime(&timeinfo);
        Serial.printf("[TIME] Synced (attempt %d): %s", s_syncAttempt,
                      asctime(&timeinfo));

        nvsSaveTime(epoch);
        s_lastSyncMs  = now;
        s_lastSaveMs  = now;
        s_syncAttempt = 0;
        s_syncPending = false;
        s_state       = TIME_ST_SYNCED;
        return true;
    }

    Serial.printf("[TIME] Attempt %d/%d failed.\n", s_syncAttempt, NTP_MAX_ATTEMPTS);

    if (s_syncAttempt >= NTP_MAX_ATTEMPTS) {
        Serial.println("[TIME] All NTP attempts failed — using fallback.");
        s_syncAttempt = 0;
        s_syncPending = false;
        s_state = (s_state == TIME_ST_SYNCED || s_state == TIME_ST_NVS_RESTORED)
                  ? TIME_ST_NVS_RESTORED   // keep whatever we have
                  : TIME_ST_SYNC_FAILED;
        return true;
    }

    return false;  // still trying
}

// -----------------------------------------------------------------------------
// Public API
// -----------------------------------------------------------------------------

void timeInit() {
    // Apply timezone immediately (affects localtime() / getLocalTime())
    setenv("TZ", configGetTimezone(), 1);
    tzset();

    // Try to restore from NVS for an approximate time before WiFi connects
    if (nvsRestoreTime()) {
        s_state = TIME_ST_NVS_RESTORED;
        Serial.printf("[TIME] State: NVS restored  TZ: %s\n", configGetTimezone());
    } else {
        s_state = TIME_ST_UNKNOWN;
        Serial.println("[TIME] No NVS backup — waiting for NTP.");
    }
}

bool timeUpdate(bool wifiJustConnected) {
    // Trigger sync if WiFi just came up, or scheduled resync
    if (wifiJustConnected) {
        s_syncPending = true;
        s_syncAttempt = 0;
        s_state       = TIME_ST_SYNCING;
    }

    if (!s_syncPending) {
        // Check for scheduled resync (every 8 hours)
        if (s_lastSyncMs > 0 &&
            (millis() - s_lastSyncMs) >= NTP_RESYNC_INTERVAL_MS) {
            Serial.println("[TIME] Scheduled NTP resync.");
            s_syncPending = true;
            s_syncAttempt = 0;
            s_state       = TIME_ST_SYNCING;
        }
    }

    // Periodic NVS save (every 5 min) to keep backup fresh
    if (timeIsValid() && !s_syncPending &&
        (millis() - s_lastSaveMs) >= NTP_SAVE_INTERVAL_MS) {
        s_lastSaveMs = millis();
        struct tm tm_info;
        if (getLocalTime(&tm_info, 100)) {
            nvsSaveTime(mktime(&tm_info));
        }
    }

    // Run NTP sync state machine
    if (s_syncPending) {
        runSyncStep();
    }

    bool changed = (s_state != s_lastState);
    s_lastState  = s_state;
    return changed;
}

void timeRequestSync() {
    s_syncPending = true;
    s_syncAttempt = 0;
    s_state = TIME_ST_SYNCING;
    Serial.println("[TIME] Manual sync requested.");
}

TimeState timeGetState()  { return s_state; }
bool      timeIsValid()   { return s_state == TIME_ST_SYNCED ||
                                   s_state == TIME_ST_NVS_RESTORED; }
time_t    timeGetEpoch()  {
    struct tm t;
    if (!getLocalTime(&t, 50)) return 0;
    return mktime(&t);
}

String timeGetFormatted() {
    struct tm t;
    if (!getLocalTime(&t, 50)) {
        return (s_state == TIME_ST_SYNCING) ? "Syncing..." : "--:--:--";
    }
    char buf[12];
    strftime(buf, sizeof(buf), "%H:%M:%S", &t);
    return String(buf);
}

String timeGetDateFormatted() {
    struct tm t;
    if (!getLocalTime(&t, 50)) return "";
    char buf[16];
    strftime(buf, sizeof(buf), "%d %b %Y", &t);
    return String(buf);
}
