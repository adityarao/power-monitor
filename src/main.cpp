// =============================================================================
// main.cpp — Powerup: mains power-cut notifier
//
// Displays on ST7789 TFT (135×240):
//   • Plug / battery icon showing current power source
//   • Live voltage reading
//   • "Running on Mains" / "Running on Battery"
//   • Footer: live time (NTP-synced, large font) with WiFi dot
//
// WiFi:  captive portal via "Powerup-Sarasiruha" AP on first boot
// Time:  NTP-synced, NVS-backed fallback, resyncs every 8 hours
// Alerts: Telegram notifications on power events (see telegram.cpp)
//
// Button behaviour:
//   BOOT (left)  — hold 3 s → open captive portal to reconfigure
//   USER (right) — single press → force NTP resync
// =============================================================================

#include <Arduino.h>
#include <TFT_eSPI.h>
#include "pins.h"
#include "adc.h"
#include "power.h"
#include "app_config.h"
#include "wifi_manager.h"
#include "time_manager.h"
#include "telegram.h"

// -----------------------------------------------------------------------------
// Timing
// -----------------------------------------------------------------------------
#define SERIAL_BAUD             115200
#define DISPLAY_REFRESH_MS        1000   // dynamic region refresh
#define BTN_DEBOUNCE_MS             50
#define BTN_PORTAL_HOLD_MS        3000   // hold BOOT this long to open portal
#define POWER_ALERT_CHECK_MS      5000   // how often to check extended outage

// -----------------------------------------------------------------------------
// Colours
// -----------------------------------------------------------------------------
#define COL_BG           TFT_BLACK
#define COL_HEADER_BG    0x1082
#define COL_MAINS_ICON   0x07FF          // cyan
#define COL_BATT_ICON    0x07E0          // green
#define COL_BATT_LOW     0xFD20          // orange
#define COL_BATT_CRIT    TFT_RED
#define COL_DIM          0x4228          // inactive icon
#define COL_VOLT_TEXT    TFT_WHITE
#define COL_STATUS_MAIN  0x07FF          // cyan
#define COL_STATUS_BATT  0xFFE0          // yellow
#define COL_FOOTER_BG    0x2945
#define COL_FOOTER_TEXT  TFT_LIGHTGREY
#define COL_WARN         0xFD20

// -----------------------------------------------------------------------------
// Layout  (portrait 135 × 240)
// -----------------------------------------------------------------------------
#define CX               (tft.width()  / 2)
#define HEADER_H         34
#define ICON_CY          93              // icons centred here
#define VOLT_Y          146              // voltage text band
#define STATUS_Y        174              // "Running on Mains/Battery"
#define FOOTER_Y        (tft.height() - 40)  // 40px footer → font 4 time fits cleanly

// -----------------------------------------------------------------------------
// Display states
// -----------------------------------------------------------------------------
typedef enum {
    DISP_WIFI_SETUP,        // captive portal active
    DISP_WIFI_CONNECTING,   // trying to connect on boot
    DISP_POWER_MONITOR,     // normal operation
    DISP_NO_WIFI            // never connected — degraded (still shows power)
} DisplayState;

// -----------------------------------------------------------------------------
// Module globals
// -----------------------------------------------------------------------------
TFT_eSPI tft;

static DisplayState  s_dispState   = DISP_WIFI_CONNECTING;
static PowerSource   s_lastSource  = POWER_UNKNOWN;
static uint32_t      s_lastRefresh = 0;

// Button state
static uint32_t      s_bootBtnDownMs = 0;
static bool          s_bootBtnHeld   = false;
static bool          s_userBtnHeld   = false;

// Power-outage alert state
// NOTE: outage duration in ms is owned by power.cpp → powerGetOutageDurationMs()
// main.cpp only tracks the human-readable timestamps and the repeat-alert timer.
static String        s_outageStartTime    = "";   // HH:MM:SS when battery began
static String        s_outageDateStr      = "";   // DD MMM YYYY when battery began
static uint32_t      s_lastExtAlertMs     = 0;   // millis() of last extended alert (0=none)
static uint32_t      s_lastAlertCheckMs   = 0;

// =============================================================================
// Icon primitives — same as before
// =============================================================================

void drawPlugIcon(int cx, int cy, uint16_t col) {
    tft.fillRect(cx - 14, cy - 34, 8, 18, col);
    tft.fillRect(cx +  6, cy - 34, 8, 18, col);
    tft.fillRoundRect(cx - 22, cy - 18, 44, 30, 5, col);
    tft.fillCircle(cx - 8, cy - 5, 4, COL_BG);
    tft.fillCircle(cx + 8, cy - 5, 4, COL_BG);
    tft.fillRect(cx - 4, cy + 12, 8, 18, col);
    tft.drawLine(cx,     cy - 14, cx - 5, cy -  4, COL_BG);
    tft.drawLine(cx - 5, cy -  4, cx + 2, cy -  4, COL_BG);
    tft.drawLine(cx + 2, cy -  4, cx - 3, cy +  6, COL_BG);
}

void drawBatteryIcon(int cx, int cy, uint8_t percent, uint16_t bodyCol) {
    const int W  = 72, H = 28;
    const int BX = cx - W / 2;
    const int BY = cy - H / 2;

    tft.drawRoundRect(BX, BY, W, H, 4, bodyCol);
    tft.fillRect(BX + W, BY + H / 4, 6, H / 2, bodyCol);

    uint16_t fillCol = (percent > 40) ? COL_BATT_ICON
                     : (percent > 20) ? COL_BATT_LOW
                                      : COL_BATT_CRIT;
    int fillW = (int)(((W - 6) * percent) / 100);
    if (fillW > 0) tft.fillRoundRect(BX + 3, BY + 4, fillW, H - 8, 2, fillCol);

    int emptyX = BX + 3 + fillW;
    int emptyW = (W - 6) - fillW;
    if (emptyW > 0) tft.fillRoundRect(emptyX, BY + 4, emptyW, H - 8, 2, 0x1082);

    char pctStr[6];
    snprintf(pctStr, sizeof(pctStr), "%d%%", percent);
    tft.setTextDatum(MC_DATUM);
    if (fillW > 22) {
        tft.setTextColor(TFT_WHITE, fillCol);
        tft.drawString(pctStr, BX + 3 + fillW / 2, cy, 1);
    } else {
        tft.setTextColor(TFT_LIGHTGREY, 0x1082);
        tft.drawString(pctStr, BX + 3 + fillW + emptyW / 2, cy, 1);
    }
}

// =============================================================================
// Screen: WiFi setup / connecting
// =============================================================================

void drawWifiSetupScreen(bool portalActive) {
    tft.fillScreen(COL_BG);

    // Header
    tft.fillRect(0, 0, tft.width(), HEADER_H, 0x0018);   // deep blue
    tft.setTextColor(COL_MAINS_ICON, 0x0018);
    tft.setTextDatum(MC_DATUM);
    tft.drawString("WiFi Setup", CX, HEADER_H / 2, 2);

    if (portalActive) {
        // AP name
        tft.setTextColor(TFT_WHITE, COL_BG);
        tft.drawString("Connect to:", CX, 55, 2);
        tft.setTextColor(COL_MAINS_ICON, COL_BG);
        tft.drawString("Powerup-", CX, 78, 2);
        tft.drawString("Sarasiruha", CX, 96, 2);

        // Instructions
        tft.setTextColor(TFT_LIGHTGREY, COL_BG);
        tft.drawString("then open browser:", CX, 122, 1);
        tft.setTextColor(TFT_YELLOW, COL_BG);
        tft.drawString("192.168.4.1", CX, 138, 2);

        tft.setTextColor(0x8410, COL_BG);   // mid-grey
        tft.drawString("to configure WiFi", CX, 162, 1);
        tft.drawString("& notifications", CX, 176, 1);

    } else {
        // Connecting to stored credentials
        tft.setTextColor(TFT_LIGHTGREY, COL_BG);
        tft.drawString("Connecting to", CX, 80, 2);
        tft.setTextColor(TFT_WHITE, COL_BG);
        tft.drawString("saved WiFi...", CX, 104, 2);
    }

    // Footer
    tft.fillRect(0, FOOTER_Y, tft.width(), tft.height() - FOOTER_Y, COL_FOOTER_BG);
    tft.setTextColor(COL_FOOTER_TEXT, COL_FOOTER_BG);
    tft.drawString(portalActive ? "Portal active" : "Please wait", CX,
                   FOOTER_Y + (tft.height() - FOOTER_Y) / 2, 2);
}

// =============================================================================
// Screen: Power Monitor (normal operation)
// =============================================================================

void drawHeader() {
    tft.fillRect(0, 0, tft.width(), HEADER_H, COL_HEADER_BG);
    tft.setTextColor(TFT_WHITE, COL_HEADER_BG);
    tft.setTextDatum(MC_DATUM);
    tft.drawString("Power Monitor", CX, HEADER_H / 2, 2);
}

void drawIconArea(PowerSource src, uint8_t pct) {
    tft.fillRect(0, HEADER_H, tft.width(), FOOTER_Y - HEADER_H, COL_BG);

    if (src == POWER_MAINS) {
        drawPlugIcon(CX, ICON_CY - 10, COL_MAINS_ICON);
        drawBatteryIcon(CX, ICON_CY + 42, pct, COL_DIM);
    } else if (src == POWER_BATTERY) {
        drawPlugIcon(CX, ICON_CY - 10, COL_DIM);
        uint16_t bc = (pct > 40) ? COL_BATT_ICON : (pct > 20) ? COL_BATT_LOW : COL_BATT_CRIT;
        drawBatteryIcon(CX, ICON_CY + 42, pct, bc);
    } else {
        drawPlugIcon(CX, ICON_CY - 10, COL_DIM);
        drawBatteryIcon(CX, ICON_CY + 42, pct, COL_DIM);
    }
}

void drawVoltage(float v) {
    char buf[12];
    snprintf(buf, sizeof(buf), "%+.2f V", v);
    tft.fillRect(0, VOLT_Y, tft.width(), 24, COL_BG);
    tft.setTextColor(COL_VOLT_TEXT, COL_BG);
    tft.setTextDatum(MC_DATUM);
    tft.drawString(buf, CX, VOLT_Y + 10, 4);
}

void drawStatusLabel(PowerSource src) {
    const char* line2 = (src == POWER_MAINS)   ? "Mains"
                      : (src == POWER_BATTERY) ? "Battery"
                                               : "...";
    uint16_t col = (src == POWER_MAINS) ? COL_STATUS_MAIN : COL_STATUS_BATT;

    tft.fillRect(0, STATUS_Y, tft.width(), 28, COL_BG);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(TFT_LIGHTGREY, COL_BG);
    tft.drawString("Running on", CX, STATUS_Y + 2, 2);
    tft.setTextColor(col, COL_BG);
    tft.drawString(line2, CX, STATUS_Y + 16, 2);
}

// -----------------------------------------------------------------------------
// Footer: live time (font 4, 26px) + WiFi dot — 40px tall band
// -----------------------------------------------------------------------------
void drawFooter() {
    const int fh     = tft.height() - FOOTER_Y;   // footer height in px
    const int timeCY = FOOTER_Y + fh / 2 - 2;     // vertical centre for text

    tft.fillRect(0, FOOTER_Y, tft.width(), fh, COL_FOOTER_BG);
    tft.setTextDatum(ML_DATUM);   // middle-left so WiFi dot doesn't clip

    String timeStr = timeGetFormatted();
    TimeState ts   = timeGetState();

    // Colour encodes time confidence
    uint16_t timeCol = (ts == TIME_ST_SYNCED)       ? 0x07E0   // green  — NTP authoritative
                     : (ts == TIME_ST_NVS_RESTORED) ? 0xFFE0   // yellow — NVS fallback
                     : (ts == TIME_ST_SYNCING)       ? COL_WARN // orange — in progress
                                                     : 0x8410;  // grey   — no time

    tft.setTextColor(timeCol, COL_FOOTER_BG);
    tft.drawString(timeStr, 8, timeCY, 4);   // font 4 = 26px — clearly legible

    // WiFi dot: green = connected, red = disconnected
    uint16_t dotCol = wifiIsConnected() ? 0x07E0 : TFT_RED;
    tft.fillCircle(tft.width() - 10, timeCY, 5, dotCol);

    Serial.printf("[DISP] Footer: %s  WiFi:%s  TimeState:%d\n",
                  timeStr.c_str(),
                  wifiIsConnected() ? "OK" : "DOWN",
                  (int)ts);
}

// -----------------------------------------------------------------------------
// Full repaint
// -----------------------------------------------------------------------------
void drawAll() {
    PowerSource src = powerGetSource();
    float       v   = powerGetVoltage();
    uint8_t     pct = powerGetPercent();

    Serial.printf("[DISP] drawAll: src=%s  v=%.2fV  pct=%d%%\n",
                  (src == POWER_MAINS) ? "Mains" :
                  (src == POWER_BATTERY) ? "Battery" : "Unknown",
                  v, pct);

    tft.fillScreen(COL_BG);
    drawHeader();
    drawIconArea(src, pct);
    drawVoltage(v);
    drawStatusLabel(src);
    drawFooter();
    s_lastSource = src;
}

// Partial refresh — dynamic regions only
void refreshDynamic() {
    PowerSource src = powerGetSource();
    if (src != s_lastSource) {
        Serial.printf("[DISP] Source changed %d→%d — full repaint\n",
                      (int)s_lastSource, (int)src);
        drawAll();
        return;
    }
    drawVoltage(powerGetVoltage());
    drawStatusLabel(src);
    drawFooter();
}

// =============================================================================
// Power alert logic
// =============================================================================
void handlePowerEvent(PowerSource newSrc, PowerSource oldSrc) {
    if (oldSrc == POWER_MAINS && newSrc == POWER_BATTERY) {
        // --- Power cut confirmed (after 3-sample debounce in power.cpp) ------
        s_outageStartTime = timeGetFormatted();
        s_outageDateStr   = timeGetDateFormatted();
        s_lastExtAlertMs  = 0;

        Serial.printf("[ALERT] *** POWER CUT ***  at %s %s  voltage=%.2fV\n",
                      s_outageDateStr.c_str(), s_outageStartTime.c_str(),
                      powerGetVoltage());

        telegramNotify(TG_EVENT_POWER_OFF, 0, s_outageStartTime);
    }
    else if (newSrc == POWER_MAINS && oldSrc == POWER_BATTERY) {
        // --- Power restored --------------------------------------------------
        // Use powerGetLastOutageDurationMs() — NOT powerGetOutageDurationMs().
        // By the time handlePowerEvent() is called, power.cpp has already cleared
        // s_outageStartMs (set to 0 when confirming the MAINS state), so
        // powerGetOutageDurationMs() would return 0. The "last completed" value
        // is saved by power.cpp just before clearing, specifically for this call.
        uint32_t durationMs  = powerGetLastOutageDurationMs();
        String   restoreTime = timeGetFormatted();
        String   restoreDate = timeGetDateFormatted();

        uint32_t secs = durationMs / 1000;
        uint32_t mins = secs / 60;
        uint32_t hrs  = mins / 60;

        Serial.printf("[ALERT] *** POWER RESTORED ***  at %s %s  outage=%uh%um%us\n",
                      restoreDate.c_str(), restoreTime.c_str(),
                      hrs, mins % 60, secs % 60);

        telegramNotify(TG_EVENT_POWER_RESTORED, durationMs, restoreTime);
        s_lastExtAlertMs = 0;
    }
    else {
        Serial.printf("[ALERT] Power transition: %s → %s  (no alert)\n",
                      (oldSrc == POWER_MAINS) ? "Mains" :
                      (oldSrc == POWER_BATTERY) ? "Battery" : "Unknown",
                      (newSrc == POWER_MAINS) ? "Mains" :
                      (newSrc == POWER_BATTERY) ? "Battery" : "Unknown");
    }
}

// Called every POWER_ALERT_CHECK_MS.
// Sends one alert at threshold, then repeats every alert_mins until mains returns.
void checkExtendedOutage() {
    // powerGetOutageDurationMs() returns 0 when not on battery
    const uint32_t elapsed = powerGetOutageDurationMs();
    if (elapsed == 0) return;

    const uint32_t thresholdMs   = (uint32_t)configGetAlertMins() * 60000UL;
    if (elapsed < thresholdMs) return;

    // First alert fires at threshold; subsequent alerts repeat every thresholdMs
    const uint32_t sinceLastAlert = (s_lastExtAlertMs == 0)
                                    ? thresholdMs
                                    : (millis() - s_lastExtAlertMs);
    if (sinceLastAlert < thresholdMs) return;

    s_lastExtAlertMs = millis();

    uint32_t secs = elapsed / 1000;
    uint32_t mins = secs / 60;
    uint32_t hrs  = mins / 60;
    Serial.printf("[ALERT] Extended outage repeat: %uh%um%us  (every %u min)\n",
                  hrs, mins % 60, secs % 60, configGetAlertMins());

    telegramNotify(TG_EVENT_EXTENDED_OUTAGE, elapsed, s_outageStartTime);
}

// =============================================================================
// Button handling
// =============================================================================
void handleButtons() {
    const uint32_t now = millis();

    // --- BOOT button: hold 3 s → open captive portal -------------------------
    bool bootDown = (digitalRead(PIN_BTN_BOOT) == LOW);
    if (bootDown) {
        if (s_bootBtnDownMs == 0) s_bootBtnDownMs = now;
        if (!s_bootBtnHeld && (now - s_bootBtnDownMs) >= BTN_PORTAL_HOLD_MS) {
            s_bootBtnHeld = true;
            Serial.println("[BTN] BOOT held — opening portal.");
            wifiStartPortal();
        }
    } else {
        s_bootBtnDownMs = 0;
        s_bootBtnHeld   = false;
    }

    // --- USER button: single press → force NTP resync -------------------------
    bool userDown = (digitalRead(PIN_BTN_USER) == LOW);
    if (userDown && !s_userBtnHeld) {
        s_userBtnHeld = true;
        Serial.println("[BTN] USER pressed — requesting NTP resync.");
        timeRequestSync();
    }
    if (!userDown) s_userBtnHeld = false;
}

// =============================================================================
// setup()
// =============================================================================
void setup() {
    Serial.begin(SERIAL_BAUD);
    delay(400);
    Serial.println("\n=== Powerup booting ===");

    // Backlight + buttons
    pinMode(PIN_TFT_BL,    OUTPUT);
    digitalWrite(PIN_TFT_BL, HIGH);
    pinMode(PIN_BTN_BOOT, INPUT_PULLUP);
    pinMode(PIN_BTN_USER, INPUT_PULLUP);

    // TFT — show connecting screen immediately so device isn't blank
    tft.init();
    tft.setRotation(0);
    tft.fillScreen(COL_BG);
    drawWifiSetupScreen(false);   // "Connecting to saved WiFi..."

    // Load persistent config first (timezone needed by timeInit)
    configLoad();

    // Calibrated ADC — must precede powerInit()
    adcInit();
    powerInit();

    // NVS time restore (works without WiFi)
    timeInit();

    // WiFi — non-blocking; may start portal
    wifiInit();

    // Update screen based on initial WiFi state
    WifiManagerState initWifiState = wifiGetState();
    Serial.printf("[SETUP] WiFi initial state: %d\n", (int)initWifiState);

    if (initWifiState == WIFI_ST_CONNECTED) {
        Serial.printf("[SETUP] WiFi connected — IP: %s\n", wifiGetIP().c_str());
        s_dispState = DISP_POWER_MONITOR;
        drawAll();
        timeRequestSync();
        telegramInit();
    } else if (initWifiState == WIFI_ST_PORTAL_ACTIVE) {
        Serial.println("[SETUP] Portal active — showing setup screen.");
        s_dispState = DISP_WIFI_SETUP;
        drawWifiSetupScreen(true);
    } else {
        Serial.println("[SETUP] WiFi pending — showing connecting screen.");
    }

    Serial.printf("[SETUP] Boot complete. Free heap: %u bytes\n", ESP.getFreeHeap());
    Serial.println("=== Entering loop() ===");
}

// =============================================================================
// loop()
// =============================================================================
void loop() {
    const uint32_t now = millis();

    // --- WiFi update ----------------------------------------------------------
    bool wifiChanged = wifiUpdate();
    WifiManagerState wifiState = wifiGetState();

    if (wifiChanged) {
        Serial.printf("[LOOP] WiFi state changed → %d\n", (int)wifiState);
        if (wifiState == WIFI_ST_CONNECTED) {
            Serial.printf("[LOOP] WiFi connected — IP: %s\n", wifiGetIP().c_str());
            if (s_dispState != DISP_POWER_MONITOR) {
                s_dispState = DISP_POWER_MONITOR;
                drawAll();
            }
            timeRequestSync();
            telegramInit();
        } else if (wifiState == WIFI_ST_PORTAL_ACTIVE) {
            Serial.println("[LOOP] Portal active.");
            s_dispState = DISP_WIFI_SETUP;
            drawWifiSetupScreen(true);
        } else if (wifiState == WIFI_ST_RECONNECTING) {
            Serial.println("[LOOP] WiFi lost — reconnecting. Footer dot goes red.");
            // Stay in power monitor — footer dot turns red automatically
        }
    }

    // --- Time update ----------------------------------------------------------
    bool wifiJustConnected = wifiChanged && (wifiState == WIFI_ST_CONNECTED);
    timeUpdate(wifiJustConnected);

    // --- Power detection ------------------------------------------------------
    bool powerChanged = powerUpdate();
    if (powerChanged) {
        PowerSource newSrc = powerGetSource();
        Serial.printf("[LOOP] Power changed: %s → %s  %.2fV  %d%%\n",
                      (s_lastSource == POWER_MAINS) ? "Mains" :
                      (s_lastSource == POWER_BATTERY) ? "Battery" : "Unknown",
                      (newSrc == POWER_MAINS) ? "Mains" :
                      (newSrc == POWER_BATTERY) ? "Battery" : "Unknown",
                      powerGetVoltage(), powerGetPercent());
        handlePowerEvent(newSrc, s_lastSource);
        drawAll();
    }

    // --- Extended outage check ------------------------------------------------
    if (now - s_lastAlertCheckMs >= POWER_ALERT_CHECK_MS) {
        s_lastAlertCheckMs = now;
        checkExtendedOutage();
    }

    // --- Telegram background update ------------------------------------------
    telegramUpdate();

    // --- Display refresh (dynamic regions only) --------------------------------
    if (s_dispState == DISP_POWER_MONITOR &&
        (now - s_lastRefresh >= DISPLAY_REFRESH_MS)) {
        s_lastRefresh = now;
        refreshDynamic();
    }

    // --- Buttons --------------------------------------------------------------
    handleButtons();

    delay(10);
}
