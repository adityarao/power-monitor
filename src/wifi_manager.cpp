// =============================================================================
// wifi_manager.cpp — WiFi connection + captive portal
// =============================================================================

#include "wifi_manager.h"
#include "app_config.h"
#include <WiFi.h>
#include <WiFiManager.h>

// -----------------------------------------------------------------------------
// Portal custom HTML / CSS — dark theme matching the TFT colour scheme
// Injected into <head> via setCustomHeadElement()
// -----------------------------------------------------------------------------
static const char PORTAL_HEAD_CSS[] PROGMEM = R"rawhtml(
<style>
  :root {
    --accent:  #00d4ff;
    --bg:      #0d1117;
    --surface: #161b22;
    --border:  #30363d;
    --text:    #e6edf3;
    --muted:   #8b949e;
  }
  * { box-sizing: border-box; }
  body {
    font-family: -apple-system, BlinkMacSystemFont, 'Segoe UI', Roboto, sans-serif;
    background: var(--bg);
    color: var(--text);
    margin: 0;
    padding: 0;
  }
  .wrap {
    max-width: 460px;
    margin: 0 auto;
    padding: 24px 16px 48px;
  }
  h1 {
    font-size: 1.4rem;
    font-weight: 700;
    color: var(--accent);
    text-align: center;
    margin-bottom: 4px;
  }
  .subtitle {
    text-align: center;
    color: var(--muted);
    font-size: 0.85rem;
    margin-bottom: 24px;
  }
  .section-label {
    font-size: 0.7rem;
    font-weight: 600;
    letter-spacing: 0.1em;
    text-transform: uppercase;
    color: var(--accent);
    margin: 24px 0 10px;
    padding-bottom: 6px;
    border-bottom: 1px solid var(--border);
  }
  label {
    display: block;
    font-size: 0.85rem;
    color: var(--muted);
    margin-bottom: 4px;
    margin-top: 14px;
  }
  input[type=text], input[type=password] {
    width: 100%;
    padding: 10px 14px;
    background: var(--surface);
    border: 1px solid var(--border);
    border-radius: 8px;
    color: var(--text);
    font-size: 1rem;
    outline: none;
    transition: border-color 0.2s;
  }
  input[type=text]:focus, input[type=password]:focus {
    border-color: var(--accent);
  }
  input[type=submit] {
    width: 100%;
    padding: 13px;
    margin-top: 24px;
    background: var(--accent);
    color: #000;
    border: none;
    border-radius: 8px;
    font-size: 1rem;
    font-weight: 700;
    cursor: pointer;
    letter-spacing: 0.02em;
  }
  input[type=submit]:hover { opacity: 0.9; }
  .info-box {
    background: var(--surface);
    border: 1px solid var(--border);
    border-radius: 8px;
    padding: 12px 16px;
    font-size: 0.82rem;
    color: var(--muted);
    margin-bottom: 16px;
    line-height: 1.5;
  }
  .info-box b { color: var(--text); }
  a { color: var(--accent); }
  /* WiFiManager scan list */
  .wrap > div > br { display: none; }
</style>
)rawhtml";

// Custom HTML injected before the WiFi form (inside .wrap div)
static const char PORTAL_BODY_HTML[] PROGMEM = R"rawhtml(
<p class='subtitle'>Power Monitor &mdash; WiFi Setup</p>
<div class='info-box'>
  Connect this device to your home WiFi so it can<br>
  <b>alert you via Telegram when power cuts happen.</b>
</div>
<p class='section-label'>&#x1F4F6; WiFi Network</p>
)rawhtml";

// Separator HTML between WiFi form and custom parameters
static const char PORTAL_PARAMS_HEADER[] PROGMEM = R"rawhtml(
<p class='section-label'>&#x1F514; Notifications (Telegram)</p>
<div class='info-box'>
  Leave blank to skip notifications for now.<br>
  You can return to this page any time by holding the <b>USER button</b> for 3 seconds.
</div>
)rawhtml";

// -----------------------------------------------------------------------------
// Module state
// -----------------------------------------------------------------------------
static WiFiManager       s_wm;
static WifiManagerState  s_state     = WIFI_ST_BOOT;
static WifiManagerState  s_lastState = WIFI_ST_BOOT;
static uint32_t          s_lastReconnectMs = 0;
static bool              s_paramsChanged   = false;

// Custom portal parameters (Feature #3 — saved but stubbed)
static WiFiManagerParameter* p_tgToken  = nullptr;
static WiFiManagerParameter* p_tgChatId = nullptr;
static WiFiManagerParameter* p_alertMin = nullptr;
static WiFiManagerParameter* p_timezone = nullptr;

// -----------------------------------------------------------------------------
// Callbacks
// -----------------------------------------------------------------------------
static void onPortalStarted(WiFiManager*) {
    s_state = WIFI_ST_PORTAL_ACTIVE;
    Serial.printf("[WiFi] Portal active — SSID: %s  IP: 192.168.4.1\n", WIFI_AP_NAME);
}

static void onParamsSaved() {
    s_paramsChanged = true;
    Serial.println("[WiFi] Portal: user saved config.");
}

// -----------------------------------------------------------------------------
// wifiInit()
// -----------------------------------------------------------------------------
void wifiInit() {
    // --- Custom parameters (values pre-filled from stored config) -------------
    char alertBuf[4];
    snprintf(alertBuf, sizeof(alertBuf), "%d", configGetAlertMins());

    // Constructor: (id, label, default_value, max_length, custom_html)
    p_tgToken  = new WiFiManagerParameter("tg_token",  "Bot Token",
                     configGetTgToken(),  CFG_MAX_TG_TOKEN - 1);
    p_tgChatId = new WiFiManagerParameter("tg_chatid", "Chat ID",
                     configGetTgChatId(), CFG_MAX_TG_CHATID - 1);
    p_alertMin = new WiFiManagerParameter("alert_mins","Alert after X minutes (default 5)",
                     alertBuf, 3);
    p_timezone = new WiFiManagerParameter("timezone",  "Timezone (POSIX, e.g. IST-5:30)",
                     configGetTimezone(), CFG_MAX_TIMEZONE - 1);

    s_wm.addParameter(p_tgToken);
    s_wm.addParameter(p_tgChatId);
    s_wm.addParameter(p_alertMin);
    s_wm.addParameter(p_timezone);

    // --- Portal appearance ---------------------------------------------------
    s_wm.setCustomHeadElement(PORTAL_HEAD_CSS);
    s_wm.setCustomMenuHTML(PORTAL_PARAMS_HEADER);   // shown above custom params
    s_wm.setTitle("Powerup Setup");

    // --- Behaviour ----------------------------------------------------------
    s_wm.setConfigPortalBlocking(false);             // non-blocking — we run loop()
    s_wm.setConnectTimeout(WIFI_CONNECT_TIMEOUT_S);
    s_wm.setConfigPortalTimeout(WIFI_PORTAL_TIMEOUT_S); // 0 = no timeout

    // Callbacks
    s_wm.setAPCallback(onPortalStarted);
    s_wm.setSaveParamsCallback(onParamsSaved);

    // Dark mode favicon tweak — minimal, optional
    s_wm.setShowPassword(false);
    s_wm.setBreakAfterConfig(true);   // exit portal loop after save

    // --- Connect / start portal ---------------------------------------------
    s_state = WIFI_ST_CONNECTING;
    Serial.println("[WiFi] Attempting connection to stored credentials...");

    bool connected = s_wm.autoConnect(WIFI_AP_NAME);

    if (connected) {
        s_state = WIFI_ST_CONNECTED;
        Serial.printf("[WiFi] Connected — IP: %s\n", WiFi.localIP().toString().c_str());
    }
    // If not connected, onPortalStarted() will have set s_state = WIFI_ST_PORTAL_ACTIVE

    WiFi.setAutoReconnect(true);   // ESP32 WiFi stack handles brief dropouts
}

// -----------------------------------------------------------------------------
// wifiUpdate()  — call every loop() tick
// -----------------------------------------------------------------------------
bool wifiUpdate() {
    s_wm.process();   // run DNS/HTTP server while portal is active

    // Persist config if user just saved the portal form
    if (s_paramsChanged) {
        s_paramsChanged = false;
        uint8_t mins = (uint8_t)atoi(p_alertMin->getValue());
        configSave(p_tgToken->getValue(),
                   p_tgChatId->getValue(),
                   mins,
                   p_timezone->getValue());
        Serial.println("[WiFi] Config persisted from portal.");
    }

    // Track actual WiFi connection state
    bool physConnected = (WiFi.status() == WL_CONNECTED);

    if (physConnected && s_state != WIFI_ST_CONNECTED) {
        s_state = WIFI_ST_CONNECTED;
        Serial.printf("[WiFi] Connected — IP: %s\n", WiFi.localIP().toString().c_str());
    }

    if (!physConnected && s_state == WIFI_ST_CONNECTED) {
        s_state = WIFI_ST_RECONNECTING;
        Serial.println("[WiFi] Connection lost — will retry.");
    }

    // Periodic reconnect attempt (the auto-reconnect stack sometimes needs a nudge)
    if (s_state == WIFI_ST_RECONNECTING) {
        const uint32_t now = millis();
        if (now - s_lastReconnectMs > WIFI_RECONNECT_INTERVAL_MS) {
            s_lastReconnectMs = now;
            Serial.println("[WiFi] Attempting reconnect...");
            WiFi.reconnect();
        }
    }

    bool changed = (s_state != s_lastState);
    s_lastState  = s_state;
    return changed;
}

// -----------------------------------------------------------------------------
// Public accessors
// -----------------------------------------------------------------------------
WifiManagerState wifiGetState()    { return s_state; }
String           wifiGetIP()       { return (WiFi.status() == WL_CONNECTED)
                                            ? WiFi.localIP().toString() : ""; }
bool             wifiIsConnected() { return WiFi.status() == WL_CONNECTED; }

void wifiStartPortal() {
    Serial.println("[WiFi] Manual portal start requested.");
    s_wm.startConfigPortal(WIFI_AP_NAME);
}
