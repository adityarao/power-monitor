#pragma once
// =============================================================================
// wifi_manager.h — WiFi connection + captive portal (WiFiManager)
//
// On boot:
//   1. Tries to connect to previously stored WiFi credentials (NVS via WiFiManager).
//   2. If no credentials or connection fails within WIFI_CONNECT_TIMEOUT_S seconds,
//      starts a captive portal AP named WIFI_AP_NAME.
//   3. User connects their phone/laptop to the AP and opens 192.168.4.1.
//   4. The portal UI collects: WiFi SSID + password, Telegram config (Feature #3),
//      alert timeout, and timezone.
//   5. On save, credentials are stored and the device reconnects automatically.
//
// In loop():
//   wifiUpdate() must be called every tick. It:
//     - runs the WiFiManager DNS/HTTP server while portal is active.
//     - monitors connection state and attempts reconnection if WiFi drops.
//     - returns true when WiFi state changes (triggers display repaint in main).
//
// WiFi credentials are stored by WiFiManager in its own NVS namespace.
// App config (Telegram, timezone) is stored via app_config.h.
// =============================================================================

#include <Arduino.h>

#define WIFI_AP_NAME              "Powerup-Sarasiruha"
#define WIFI_CONNECT_TIMEOUT_S    20    // seconds to wait for stored creds before portal
#define WIFI_PORTAL_TIMEOUT_S      0    // 0 = portal stays open until user saves (no timeout)
#define WIFI_RECONNECT_INTERVAL_MS 15000  // try reconnect every 15 s if dropped

typedef enum {
    WIFI_ST_BOOT,           // initial state, not yet tried
    WIFI_ST_CONNECTING,     // trying stored credentials
    WIFI_ST_PORTAL_ACTIVE,  // captive portal running, waiting for user input
    WIFI_ST_CONNECTED,      // connected to router
    WIFI_ST_RECONNECTING,   // connection lost, attempting reconnect
    WIFI_ST_FAILED          // gave up (shouldn't happen with infinite portal)
} WifiManagerState;

// -----------------------------------------------------------------------------
// Public API
// -----------------------------------------------------------------------------

/**
 * @brief Initialise WiFi manager. Non-blocking — starts portal if needed.
 *        Call after configLoad() in setup().
 */
void wifiInit();

/**
 * @brief Process WiFi manager — call every loop() tick.
 * @return true if WiFi state changed (caller should update display).
 */
bool wifiUpdate();

WifiManagerState wifiGetState();

/** Returns connected IP as string, or "" if not connected. */
String wifiGetIP();

/** True if WiFi is currently connected (WL_CONNECTED). */
bool wifiIsConnected();

/** Force the captive portal to open (e.g. user holds button). */
void wifiStartPortal();
