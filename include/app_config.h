#pragma once
// =============================================================================
// app_config.h — Persistent application configuration (ESP32 NVS / Preferences)
//
// Stores user-configurable values that survive reboots. Values are written by
// the WiFi captive portal and read by the rest of the application.
//
// NVS namespace: "powerup"
//
// Keys stored:
//   tg_token    — Telegram bot token (Feature #3)
//   tg_chatid   — Telegram chat ID   (Feature #3)
//   alert_mins  — minutes before extended-outage alert (Feature #3, default 5)
//   timezone    — POSIX TZ string (default "IST-5:30")
// =============================================================================

#include <Arduino.h>

// Defaults
#define CFG_DEFAULT_ALERT_MINS   5
#define CFG_DEFAULT_TIMEZONE     "IST-5:30"   // India Standard Time UTC+5:30
#define CFG_DEFAULT_TG_TOKEN     ""
#define CFG_DEFAULT_TG_CHATID    ""

// Maximum field lengths (including null terminator)
#define CFG_MAX_TG_TOKEN    80
#define CFG_MAX_TG_CHATID   24
#define CFG_MAX_TIMEZONE    24

// -----------------------------------------------------------------------------
// Public API
// -----------------------------------------------------------------------------

/** Load all config values from NVS. Call once in setup(). */
void configLoad();

/** Persist all config values to NVS. Called by wifi_manager after portal save. */
void configSave(const char* tgToken,
                const char* tgChatId,
                uint8_t     alertMins,
                const char* timezone);

// Getters — always return valid defaults if NVS is empty
const char* configGetTgToken();
const char* configGetTgChatId();
uint8_t     configGetAlertMins();
const char* configGetTimezone();

/** True once configLoad() has been called. */
bool configIsLoaded();
