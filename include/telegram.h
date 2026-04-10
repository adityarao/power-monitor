#pragma once
// =============================================================================
// telegram.h — Feature #3 STUB: Telegram bot alerts
//
// IMPLEMENTATION PENDING — stubs log to Serial only.
//
// Planned behaviour when implemented:
//   • telegramInit()  — validate token from app_config, verify bot is reachable
//   • On POWER_BATTERY event  → send "⚡ Power cut detected at HH:MM"
//   • On POWER_MAINS  event  → send "✅ Power restored at HH:MM (out for Xm Ys)"
//   • If outage exceeds configGetAlertMins() → send escalation alert
//   • telegramUpdate() polls for incoming commands (configuring bot via chat)
//
// Requires: WiFi connected, valid bot token + chat ID in app_config.
// Library needed (uncomment in platformio.ini): bblanchon/ArduinoJson
// HTTP calls via ESP32 built-in HTTPClient over HTTPS (port 443).
// =============================================================================

#include <Arduino.h>

typedef enum {
    TG_EVENT_POWER_OFF,          // mains lost → battery
    TG_EVENT_POWER_RESTORED,     // battery → mains
    TG_EVENT_EXTENDED_OUTAGE     // outage exceeded alert_mins threshold
} TelegramEvent;

// -----------------------------------------------------------------------------
// Public API (stubs)
// -----------------------------------------------------------------------------

/** Call once after WiFi is connected and config is loaded. */
void telegramInit();

/**
 * @brief Fire a power event notification.
 * @param event       What happened.
 * @param durationMs  How long the outage lasted (relevant for RESTORED / EXTENDED).
 * @param timestamp   Human-readable time string at the moment of event.
 */
void telegramNotify(TelegramEvent event, uint32_t durationMs, const String& timestamp);

/** Call every loop() — handles async send queue and incoming command polling. */
void telegramUpdate();

/** True if bot is configured and last send succeeded. */
bool telegramIsReady();
