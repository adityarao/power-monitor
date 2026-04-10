// =============================================================================
// telegram.cpp — Telegram bot: alerts + command polling
//
// Outbound alerts (sent by the device):
//   ⚡ Power Shutdown   — source goes MAINS → BATTERY (after debounce)
//   ✅ Power Restored   — source goes BATTERY → MAINS
//   🚨 Still Out!       — repeated every alert_mins while still on battery
//
// Inbound commands (polled via getUpdates):
//   "hi"  / "Hello"     → friendly greeting + current status
//   "status" / "/status" → full power status
//
// Implementation notes:
//   • HTTPClient + WiFiClientSecure (setInsecure — acceptable for home IoT)
//   • No ArduinoJson — JSON payload built/parsed with simple string ops
//   • Failed sends are queued and retried every TG_RETRY_INTERVAL_MS (30 s)
//   • getUpdates uses offset to ack messages so they aren't received twice
// =============================================================================

#include "telegram.h"
#include "app_config.h"
#include "wifi_manager.h"
#include "power.h"
#include "time_manager.h"

#include <Arduino.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>

// -----------------------------------------------------------------------------
// Constants
// -----------------------------------------------------------------------------
#define TG_API_BASE           "https://api.telegram.org/bot"
#define TG_HTTP_TIMEOUT_MS     8000
#define TG_RETRY_INTERVAL_MS  30000   // retry failed outbound msg every 30 s
#define TG_POLL_INTERVAL_MS   12000   // getUpdates poll interval (12 s)

// -----------------------------------------------------------------------------
// Module state
// -----------------------------------------------------------------------------
static bool     s_ready        = false;
static String   s_pendingMsg   = "";
static uint32_t s_lastRetryMs  = 0;
static uint32_t s_lastPollMs   = 0;
static long     s_lastUpdateId = -1;   // highest update_id acknowledged so far

// -----------------------------------------------------------------------------
// Internal helpers
// -----------------------------------------------------------------------------

static String formatDuration(uint32_t ms) {
    uint32_t s = ms / 1000, m = s / 60, h = m / 60;
    char buf[24];
    if (h > 0)      snprintf(buf, sizeof(buf), "%uh %um %us", h, m % 60, s % 60);
    else if (m > 0) snprintf(buf, sizeof(buf), "%um %us", m, s % 60);
    else            snprintf(buf, sizeof(buf), "%us", s);
    return String(buf);
}

// Escape characters that would break a JSON string literal
static String jsonEscape(const String& s) {
    String out = s;
    out.replace("\\", "\\\\");
    out.replace("\"", "\\\"");
    out.replace("\n", "\\n");
    return out;
}

// Low-level POST to sendMessage. Returns true on HTTP 200.
static bool tgPost(const String& text) {
    if (!wifiIsConnected()) {
        Serial.println("[TG] send skipped — no WiFi");
        return false;
    }
    if (strlen(configGetTgToken()) == 0 || strlen(configGetTgChatId()) == 0) {
        Serial.println("[TG] send skipped — token/chatId missing");
        return false;
    }

    WiFiClientSecure client;
    client.setInsecure();
    client.setTimeout(TG_HTTP_TIMEOUT_MS / 1000);

    HTTPClient http;
    String url = String(TG_API_BASE) + configGetTgToken() + "/sendMessage";
    if (!http.begin(client, url)) { Serial.println("[TG] http.begin failed"); return false; }
    http.setTimeout(TG_HTTP_TIMEOUT_MS);
    http.addHeader("Content-Type", "application/json");

    String body = "{\"chat_id\":\"" + String(configGetTgChatId()) +
                  "\",\"text\":\"" + jsonEscape(text) + "\"}";

    Serial.printf("[TG] POST  body=%.80s\n", body.c_str());
    int code = http.POST(body);
    String resp = http.getString();
    http.end();

    Serial.printf("[TG] Response: HTTP %d  %.80s\n", code, resp.c_str());
    return (code == 200);
}

static void sendOrQueue(const String& text) {
    if (!tgPost(text)) {
        Serial.println("[TG] Queuing for retry.");
        s_pendingMsg  = text;
        s_lastRetryMs = millis();
    } else {
        s_pendingMsg = "";
    }
}

// Build a complete status string for use in replies
static String buildStatusMessage() {
    PowerSource src      = powerGetSource();
    float       voltage  = powerGetVoltage();
    uint8_t     pct      = powerGetPercent();
    uint32_t    outagMs  = powerGetOutageDurationMs();
    String      timeStr  = timeGetFormatted();
    String      dateStr  = timeGetDateFormatted();

    String msg;
    msg  = "\U0001f4ca Powerup Status\n";           // 📊
    msg += "\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\n";  // ─────────

    if (src == POWER_MAINS) {
        msg += "\u26a1 Mains: Active\n";             // ⚡
    } else if (src == POWER_BATTERY) {
        msg += "\U0001f534 MAINS POWER: OFF\n";      // 🔴
    } else {
        msg += "\u2753 Source: Unknown\n";            // ❓
    }

    char voltBuf[12];
    snprintf(voltBuf, sizeof(voltBuf), "%+.2fV", voltage);
    msg += "\U0001f50b Battery: " + String(voltBuf);  // 🔋
    if (src == POWER_BATTERY) {
        msg += "  (" + String(pct) + "%)";
    }
    msg += "\n";

    if (outagMs > 0) {
        msg += "\u23f1 Outage running: " + formatDuration(outagMs) + "\n";  // ⏱
    }

    msg += "\U0001f4c5 " + dateStr + "  " + timeStr + "\n";  // 📅

    if (src == POWER_MAINS && outagMs == 0) {
        msg += "\u2705 All systems normal";           // ✅
    }

    return msg;
}

// -----------------------------------------------------------------------------
// getUpdates parser — no JSON library needed
//
// Telegram response structure (simplified):
//   {"ok":true,"result":[
//     {"update_id":123, "message":{"text":"status","chat":{"id":456}}}
//   ]}
//
// We scan for every "update_id": and "text": pair, track the max update_id,
// and respond to recognised commands.
// -----------------------------------------------------------------------------
static void pollCommands() {
    if (!s_ready || !wifiIsConnected()) return;
    if (millis() - s_lastPollMs < TG_POLL_INTERVAL_MS) return;
    s_lastPollMs = millis();

    WiFiClientSecure client;
    client.setInsecure();
    client.setTimeout(6);   // 6 s socket timeout

    HTTPClient http;
    String url = String(TG_API_BASE) + configGetTgToken() +
                 "/getUpdates?limit=5&timeout=1&offset=" +
                 String(s_lastUpdateId + 1);

    if (!http.begin(client, url)) return;
    http.setTimeout(8000);
    int code = http.GET();
    if (code != 200) { http.end(); return; }

    String resp = http.getString();
    http.end();

    Serial.printf("[TG] getUpdates: HTTP %d  len=%d\n", code, resp.length());
    if (resp.indexOf("\"result\":[]") >= 0) return;   // no new messages

    // Scan through all update_id / text pairs in one pass
    int searchFrom = 0;
    long maxId = s_lastUpdateId;

    while (true) {
        // Find next update_id
        int uidPos = resp.indexOf("\"update_id\":", searchFrom);
        if (uidPos < 0) break;
        uidPos += 12;

        long uid = resp.substring(uidPos, uidPos + 12).toInt();
        if (uid > maxId) maxId = uid;

        // Find the "text": that belongs to this update (search forward)
        int textPos = resp.indexOf("\"text\":\"", uidPos);
        int nextUid = resp.indexOf("\"update_id\":", uidPos + 1);
        // Make sure we don't grab text from the NEXT update
        if (textPos < 0 || (nextUid > 0 && textPos > nextUid)) {
            searchFrom = uidPos + 1;
            continue;
        }
        textPos += 8;  // skip past "text":"
        int textEnd = resp.indexOf("\"", textPos);
        if (textEnd < 0) { searchFrom = uidPos + 1; continue; }

        String text = resp.substring(textPos, textEnd);
        text.trim();
        Serial.printf("[TG] Received update_id=%ld  text='%s'\n", uid, text.c_str());

        // --- Command dispatch ------------------------------------------------
        String lc = text;
        lc.toLowerCase();

        if (lc == "hi" || lc == "hello" || lc == "/start") {
            String reply = "\U0001f44b Hi! I'm Powerup, your power-cut monitor.\n\n"
                           + buildStatusMessage();
            tgPost(reply);

        } else if (lc == "status" || lc == "/status" || lc == "s") {
            tgPost(buildStatusMessage());

        } else if (lc == "voltage" || lc == "/voltage" || lc == "v") {
            char buf[16];
            snprintf(buf, sizeof(buf), "%+.2fV", powerGetVoltage());
            String reply = "\U0001f50b Voltage: " + String(buf) +
                           "  (" + String(powerGetPercent()) + "%)";
            tgPost(reply);

        } else {
            // Unknown command — helpful nudge
            String reply = "\u2753 Unknown command: '" + text + "'\n"
                           "Try: status  voltage  hi";
            tgPost(reply);
        }

        searchFrom = uidPos + 1;
    }

    // Advance offset so processed updates aren't returned again
    if (maxId > s_lastUpdateId) {
        s_lastUpdateId = maxId;
        Serial.printf("[TG] Offset advanced to %ld\n", s_lastUpdateId + 1);
    }
}

// =============================================================================
// Public API
// =============================================================================

void telegramInit() {
    s_ready = false;

    if (!wifiIsConnected()) {
        Serial.println("[TG] Init skipped — no WiFi");
        return;
    }
    if (strlen(configGetTgToken()) == 0) {
        Serial.println("[TG] Init skipped — no token");
        return;
    }
    if (strlen(configGetTgChatId()) == 0) {
        Serial.println("[TG] Init skipped — no chat ID");
        return;
    }

    // Verify via getMe (check for "ok":true without JSON parser)
    WiFiClientSecure client;
    client.setInsecure();
    client.setTimeout(TG_HTTP_TIMEOUT_MS / 1000);

    HTTPClient http;
    String url = String(TG_API_BASE) + configGetTgToken() + "/getMe";
    Serial.printf("[TG] Verifying bot...\n");
    if (!http.begin(client, url)) return;
    http.setTimeout(TG_HTTP_TIMEOUT_MS);
    int code = http.GET();
    String resp = http.getString();
    http.end();

    Serial.printf("[TG] getMe HTTP %d  %.80s\n", code, resp.c_str());

    if (code == 200 && resp.indexOf("\"ok\":true") >= 0) {
        s_ready = true;
        Serial.println("[TG] Bot verified — alerts and commands active.");
    } else {
        Serial.printf("[TG] Bot verification FAILED (HTTP %d) — check token.\n", code);
    }
}

// -----------------------------------------------------------------------------
void telegramNotify(TelegramEvent event, uint32_t durationMs, const String& timestamp) {
    if (!s_ready) {
        Serial.printf("[TG] Not ready — event %d dropped\n", (int)event);
        return;
    }

    String date = timeGetDateFormatted();
    float  vbat = powerGetVoltage();
    String msg;

    switch (event) {

        case TG_EVENT_POWER_OFF: {
            char vbuf[10];
            snprintf(vbuf, sizeof(vbuf), "%+.2fV", vbat);
            msg  = "\u26a1 Power Shutdown\n";                            // ⚡
            msg += "\U0001f4c5 " + date + "  " + timestamp + "\n";      // 📅
            msg += "\U0001f50b Battery: " + String(vbuf);                // 🔋
            break;
        }

        case TG_EVENT_POWER_RESTORED: {
            String dur = formatDuration(durationMs);
            msg  = "\u2705 Power Restored\n";                            // ✅
            msg += "\U0001f4c5 " + date + "  " + timestamp + "\n";      // 📅
            msg += "\u23f1 Down for: " + dur;                            // ⏱
            break;
        }

        case TG_EVENT_EXTENDED_OUTAGE: {
            char vbuf[10];
            snprintf(vbuf, sizeof(vbuf), "%+.2fV", vbat);
            String dur = formatDuration(durationMs);
            msg  = "\U0001f6a8 Power Failure \u2014 Still Out!\n";      // 🚨 —
            msg += "\U0001f4c5 " + date + "  " + timestamp + "\n";      // 📅
            msg += "\u23f1 Out for: " + dur + "\n";                      // ⏱
            msg += "\U0001f50b Battery: " + String(vbuf);                // 🔋
            break;
        }
    }

    Serial.printf("[TG] Notify event=%d\n%s\n", (int)event, msg.c_str());
    sendOrQueue(msg);
}

// -----------------------------------------------------------------------------
void telegramUpdate() {
    // Retry any queued outbound message
    if (s_pendingMsg.length() > 0 && wifiIsConnected()) {
        if (millis() - s_lastRetryMs >= TG_RETRY_INTERVAL_MS) {
            s_lastRetryMs = millis();
            Serial.println("[TG] Retrying queued message...");
            if (tgPost(s_pendingMsg)) {
                Serial.println("[TG] Queued message sent.");
                s_pendingMsg = "";
            }
        }
    }

    // Poll for incoming commands
    pollCommands();
}

bool telegramIsReady() { return s_ready; }
