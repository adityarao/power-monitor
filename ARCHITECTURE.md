# Powerup — Architecture Reference

> TTGO T-Display (ESP32-WROOM) power-cut notifier.
> Detects mains/battery transitions, shows live voltage + NTP time, and sends Telegram alerts to configured recipients.

---

## Board

| Property | Value |
|---|---|
| MCU | ESP32-WROOM-32 (dual-core Xtensa LX6, 240 MHz) |
| Flash | 4 MB |
| RAM | 520 KB SRAM |
| Display | ST7789 1.14" IPS, 135 × 240, SPI via ribbon cable |
| USB | USB-C → CP2102 / CH9102 USB-UART bridge |
| Power | USB-C 5 V or LiPo via JST connector, TP4054 charger IC |
| Buttons | BOOT (GPIO 0, active LOW) · RESET (RST, hardware) |

---

## Toolchain

- **PlatformIO** + **Arduino framework** (board: `esp32dev`)
- Upload speed: `115200` — forced slow; CP2102/CH9102 unreliable at higher speeds; manual BOOT-hold required during flash
- TFT_eSPI configured via `build_flags` `-D TFT_*` only — never edit `User_Setup.h` in `.pio/libdeps/`
- Libraries: `bodmer/TFT_eSPI`, `tzapu/WiFiManager`

---

## Source Layout

```
ttgo-hello-world/
├── platformio.ini
├── include/
│   ├── pins.h           — all GPIO #defines (single source of truth)
│   ├── adc.h            — calibrated ADC public API
│   ├── power.h          — power source detection (hysteresis + debounce)
│   ├── app_config.h     — persistent app config (Preferences / NVS)
│   ├── wifi_manager.h   — WiFi connection + captive portal
│   ├── time_manager.h   — NTP sync, NVS fallback, resync scheduler
│   └── telegram.h       — Telegram alerts + bot command polling
└── src/
    ├── main.cpp         — setup/loop, display logic, power event handler
    ├── adc.cpp          — esp_adc_cal wrapper
    ├── power.cpp        — hysteresis + debounce + outage duration tracking
    ├── app_config.cpp   — NVS read/write for app settings
    ├── wifi_manager.cpp — WiFiManager integration
    ├── time_manager.cpp — NTP + NVS time fallback
    └── telegram.cpp     — HTTPClient alerts + getUpdates command polling
```

---

## Module Responsibilities

### `pins.h`
Single source of truth for every GPIO. `platformio.ini` `-D TFT_*` flags must match this file — they serve TFT_eSPI at compile time; `pins.h` serves application code at runtime.

### `adc.h / adc.cpp`
Wraps `esp_adc_cal_characterize` / `esp_adc_cal_raw_to_voltage`. Replaces raw `analogRead`.
- ADC1 only (GPIO 32–39). ADC2 is shared with the WiFi radio — never use ADC2 when WiFi is active.
- 11 dB attenuation → 0–3.9 V input range; suitable for the 1:2 battery divider.
- 32-sample averaging for battery reads.
- Calibration tier logged at boot: *eFuse Two Point* > *eFuse Vref* > *Default 1100 mV*.

### `power.h / power.cpp`
Three-layer defence against false power-state transitions:

**Layer 1 — Hysteresis thresholds**

| Voltage | Decision |
|---|---|
| > 4.50 V | Unambiguously MAINS |
| < 4.30 V | Unambiguously BATTERY |
| 4.30–4.50 V | Dead-band → resolved by layers 2 & 3 |

Why 4.50 V: some TTGO T-Display revisions route VIN (USB 5 V) through the 100k/100k divider to GPIO 34, making USB read as ~5 V and battery as ≤ 4.2 V. 4.50 V sits cleanly between the two. A pure-VBAT board reads ≤ 4.2 V on battery and still well below 4.50 V on the charging rail, so the threshold holds either way.

Hysteresis: to *leave* MAINS you must drop below 4.30 V; to *enter* MAINS you must rise above 4.50 V. This prevents oscillation near either boundary.

**Layer 2 — Rolling voltage trend**
- Least-squares slope over a 10-sample ring buffer (one sample every 5 s = ~50 s history)
- Positive slope → rising → mains/charging
- Negative/flat → falling → battery
- Only consulted when voltage is in the 4.30–4.50 V dead-band

**Layer 3 — Consecutive-sample debounce**
- A candidate state must appear for `POWER_DEBOUNCE_COUNT` = 3 consecutive samples before the confirmed state changes
- 3 samples × 5 s = **15 seconds of stability required**
- A single ADC spike cannot trigger an alert

**Outage duration tracking (owned by power.cpp)**
- `s_outageStartMs` set when source confirms BATTERY
- `s_lastOutageDurationMs` saved *before* `s_outageStartMs` is cleared on mains restore — this is critical: by the time `handlePowerEvent()` is called, the cleared timestamp would otherwise return 0
- `powerGetOutageDurationMs()` — ms since current outage started (0 if on mains)
- `powerGetLastOutageDurationMs()` — duration of the most recently *completed* outage; safe to read in `handlePowerEvent()` after a mains-restore transition

**Why `powerGetLastOutageDurationMs()` exists (bug history):**
The original code read `powerGetOutageDurationMs()` inside `handlePowerEvent()` to get the outage length when power was restored. This always returned 0 because `powerUpdate()` clears `s_outageStartMs` when confirming the MAINS state — *before* returning `true` to the caller. The fix stores a snapshot of the duration immediately before the clear.

**Note on TP4054 CHRG pin:** The charger IC has an open-drain CHRG pin (LOW = charging). Many TTGO T-Display revisions do not route this to any ESP32 GPIO. Verify with a multimeter (DC voltage mode, probe SOT-23-5 legs near JST connector while USB is connected — CHRG reads ~0 V when charging). If found, trace to GPIO with continuity mode, add `PIN_CHRG_STATUS` to `pins.h`, and elevate it to highest-priority in `power.cpp`.

### `app_config.h / app_config.cpp`
Thin wrapper around ESP32 `Preferences` (NVS). NVS namespace: `"powerup"`.

| Key | Type | Default | Source |
|---|---|---|---|
| `tg_token` | String | `""` | Portal |
| `tg_chatid` | String | `""` | Portal |
| `alert_mins` | uint8 | `5` | Portal |
| `timezone` | String | `"IST-5:30"` | Portal |

In-memory cache avoids repeated NVS reads. `configLoad()` must be called before `timeInit()` (timezone) and `wifiInit()` (pre-filling portal fields). All values survive reboots and power cuts. WiFiManager stores WiFi credentials in its own NVS namespace separately — a `resetSettings()` call clears WiFi credentials but leaves the `"powerup"` namespace intact.

### `wifi_manager.h / wifi_manager.cpp`
Non-blocking WiFiManager integration.

**Boot flow:**
1. `wifiInit()` calls `wifiManager.autoConnect("Powerup-Sarasiruha")` (non-blocking)
2. Stored credentials connect within `WIFI_CONNECT_TIMEOUT_S` (20 s) → `WIFI_ST_CONNECTED`
3. Otherwise → portal starts → `WIFI_ST_PORTAL_ACTIVE`

**Portal:**
- AP SSID: `Powerup-Sarasiruha`
- AP IP: `192.168.4.1` (fixed by WiFiManager)
- Custom dark-theme CSS injected via `setCustomHeadElement()`
- Custom parameters: Telegram Bot Token, Chat ID, Alert Minutes, Timezone
- On save: `configSave()` persists values; device reconnects automatically
- Portal timeout: none — stays open until user saves

**Loop:**
- `wifiUpdate()` calls `wm.process()` (DNS/HTTP server tick)
- Monitors `WiFi.status()` for drops → `WIFI_ST_RECONNECTING`
- Periodic `WiFi.reconnect()` every 15 s if dropped

**Button override:** Hold BOOT for 3 s → `wifiStartPortal()` — reconfigure without reflashing.

**Multi-recipient alerts:** The `tg_chatid` field accepts either an individual chat ID or a Telegram **group** chat ID (negative number, e.g. `-100123456789`). The recommended approach for family-wide alerts is a shared Telegram group — create the group, add all family members and the bot, then enter the group chat ID in the portal. No code changes needed. An alternative self-service `/subscribe` command system can be added to `telegram.cpp` if individual (private) notifications are preferred.

### `time_manager.h / time_manager.cpp`
NTP sync with NVS fallback.

**States:** `UNKNOWN` → `SYNCING` → `SYNCED` | `NVS_RESTORED` | `SYNC_FAILED`

**NTP servers (in order):** `pool.ntp.org`, `time.google.com`, `time.cloudflare.com`

**Sync strategy:**
- Up to 8 attempts per session, 1.5 s apart (non-blocking state machine)
- On success: `settimeofday()` updates the ESP32 RTC; epoch saved to NVS namespace `"pwrup_time"`
- Resync every 8 hours
- NVS save every 5 minutes (keeps fallback fresh between resyncs)

**Fallback:**
- On boot, restores epoch from NVS and advances by elapsed `millis()` since save
- Accuracy: ±ESP32 crystal drift (~20 ppm ≈ 1.7 s/day)

**Timezone:** POSIX TZ string from `configGetTimezone()` (default `"IST-5:30"` = UTC+5:30). Applied via `setenv("TZ", ...)` + `tzset()`.

**Footer time colours:**
- 🟢 Green = NTP synced (authoritative)
- 🟡 Yellow = NVS fallback (approximate)
- 🟠 Orange = sync in progress
- ⬜ Grey = no time at all

### `telegram.h / telegram.cpp`
Live implementation via `HTTPClient` + `WiFiClientSecure`. No ArduinoJson dependency — JSON payloads built and parsed with string operations.

**Outbound alerts:**

| Event | Trigger | Message |
|---|---|---|
| `TG_EVENT_POWER_OFF` | MAINS → BATTERY (confirmed) | ⚡ Power Shutdown · date · time · battery voltage |
| `TG_EVENT_POWER_RESTORED` | BATTERY → MAINS (confirmed) | ✅ Power Restored · date · time · outage duration |
| `TG_EVENT_EXTENDED_OUTAGE` | Outage ≥ alert_mins, repeated every alert_mins | 🚨 Still Out · date · time · elapsed · voltage |

**Inbound commands (polled every 12 s via getUpdates):**

| Command | Response |
|---|---|
| `hi` / `hello` / `/start` | Greeting + full status block |
| `status` / `s` / `/status` | Full status: source, voltage, %, outage duration, date/time |
| `voltage` / `v` / `/voltage` | Voltage and % only |
| anything else | "Unknown command" with hint |

**getUpdates implementation:**
- Polls `/getUpdates?limit=5&timeout=1&offset=<lastId+1>` every 12 s
- Tracks `lastUpdateId` (in-memory) and advances offset after each poll so messages are not processed twice
- `lastUpdateId` resets to -1 on reboot — Telegram retains unacknowledged messages, so messages sent while device was offline will be received and processed on next boot

**Retry queue:** Failed sends (WiFi blip at moment of event) are stored in `s_pendingMsg` and retried every 30 s. Only the most recent failed message is queued; extended-outage repeats handle older events naturally.

**Bot setup (one-time):**
1. Create bot via `@BotFather` → copy token into portal
2. Send any message to the bot, then open `https://api.telegram.org/bot<TOKEN>/getUpdates` in a browser to find your `chat.id`
3. For family alerts: create a Telegram group → add all members + bot → use the group's (negative) chat_id

### `main.cpp`
Owns the display and event routing.

**Display states:**

| State | Screen shown |
|---|---|
| `DISP_WIFI_CONNECTING` | "Connecting to saved WiFi..." |
| `DISP_WIFI_SETUP` | Portal instructions: AP name + 192.168.4.1 |
| `DISP_POWER_MONITOR` | Full power monitor (icons + voltage + status + footer) |

**Power event flow:**
```
powerUpdate() returns true (after 3-sample debounce)
    → handlePowerEvent(newSrc, oldSrc)
        BATTERY event → record s_outageStartTime / s_outageDateStr
                      → telegramNotify(TG_EVENT_POWER_OFF, ...)
        MAINS event   → read powerGetLastOutageDurationMs()  ← snapshot saved before clear
                      → telegramNotify(TG_EVENT_POWER_RESTORED, duration, ...)
    → drawAll()   // full repaint swaps active/dim icons

checkExtendedOutage() — polled every 5 s
    → powerGetOutageDurationMs() ≥ alert_mins threshold
    → fires immediately at threshold, then repeats every alert_mins interval
    → telegramNotify(TG_EVENT_EXTENDED_OUTAGE, elapsed, ...)
```

**Button assignments:**

| Button | Action | Result |
|---|---|---|
| BOOT (GPIO 0) | Hold 3 s | Open captive portal |
| USER (GPIO 35) | Single press | Force NTP resync |

---

## Display Layout (portrait 135 × 240)

```
 y=0   ┌─────────────────┐
       │  Power Monitor  │  header (dark blue-grey)
 y=34  ├─────────────────┤
       │                 │
       │   ⚡ plug icon  │  CYAN = mains active, dim = inactive
       │                 │
       │ ┌────────────┐▌ │
       │ │ ██████░░░░ │▌ │  battery icon, fill = charge %
       │ └────────────┘▌ │  GREEN >40% / ORANGE >20% / RED ≤20%
       │                 │
       │    +4.08 V      │  font 4 (26 px), always signed
       │                 │
       │   Running on    │  grey
       │     Mains       │  CYAN (mains) or YELLOW (battery)
       │                 │
y=200  ├─────────────────┤
       │  10:45:32    ●  │  40px footer — font 4 time (🟢/🟡/🟠/⬜)
       │                 │  WiFi dot right edge (🟢 connected / 🔴 dropped)
y=240  └─────────────────┘
```

---

## Pin Reference

| Signal | GPIO | Notes |
|---|---|---|
| TFT MOSI | 19 | |
| TFT SCLK | 18 | |
| TFT CS | 5 | Active LOW |
| TFT DC | 16 | |
| TFT RST | 23 | |
| TFT BL | 4 | HIGH = on |
| BOOT button | 0 | Active LOW; hold 3 s = open portal |
| User button | 35 | Active LOW; press = NTP resync |
| VBAT ADC | 34 | ADC1_CH6, input-only, 100k/100k divider |
| I2C SDA | 21 | Free for sensors |
| I2C SCL | 22 | Free for sensors |
| UART1 TX | 17 | Free |
| UART1 RX | 39 | Input-only |

---

## Known Constraints & Gotchas

**Flashing** — Hold BOOT → tap RESET → release BOOT → trigger upload. Upload speed = 115200 always.

**ADC2 / WiFi conflict** — ADC2 (GPIO 0, 2, 4, 12–15, 25–27) returns garbage while WiFi is active. Use ADC1 only.

**BOOT button (GPIO 0)** — Bootloader pulls LOW during programming. Never drive HIGH externally.

**TFT_eSPI User_Setup.h** — `-D USER_SETUP_LOADED=1` suppresses it. Do not edit the file inside `.pio/libdeps/`.

**Power detection thresholds are board-specific** — Some TTGO T-Display revisions route VIN (USB 5 V) to GPIO 34; others route VBAT (LiPo ≤ 4.2 V). Confirmed working thresholds for this board: 4.50 V high / 4.30 V low. If a different board revision is used, check Serial output `[PWR] Init` voltage with USB connected and adjust `POWER_THRESH_MAINS_HIGH` / `POWER_THRESH_MAINS_LOW` in `power.h`.

**use-after-clear bug (resolved)** — `powerUpdate()` clears `s_outageStartMs` when confirming a MAINS state. Reading `powerGetOutageDurationMs()` after this point returns 0. Always use `powerGetLastOutageDurationMs()` inside `handlePowerEvent()` when power is restored — this value is saved before the clear.

**WiFiManager credentials vs app config** — WiFiManager stores WiFi credentials in its own NVS namespace. `wifiManager.resetSettings()` clears only WiFi credentials; Telegram token, chat ID, alert threshold, and timezone in the `"powerup"` namespace are unaffected.

**Time accuracy during outage** — If WiFi is also lost during a power cut (router on battery), time continues from the NVS snapshot using `millis()`. Drift ≈ 20 ppm ≈ 1.7 s/day — negligible for alert timestamps.

**Telegram getUpdates offset** — `lastUpdateId` is in-memory and resets to -1 on reboot. Messages sent to the bot while the device was offline will be replayed on next boot. This is usually desirable (e.g. a `/status` sent during the outage gets answered when power returns).

**ADC calibration tier** — Most TTGO units land on *Default Vref* (±5–10%). Sufficient for threshold-based detection; battery percentage is approximate (linear 3.3 V–4.2 V curve).

---

## Serial Monitor Debug Reference

The Serial monitor (115200 baud) emits tagged lines for every subsystem:

| Prefix | Subsystem |
|---|---|
| `[CFG]` | app_config — NVS load/save |
| `[ADC]` | Calibration tier at boot |
| `[PWR]` | Every voltage sample, debounce counter, state confirmations |
| `[ALERT]` | Power cut / restored events in main.cpp |
| `[TG]` | Every Telegram HTTP call, response code, command dispatch |
| `[WiFi]` | Connection state changes, portal start, reconnects |
| `[TIME]` | NTP attempt results, NVS save/restore |
| `[DISP]` | Full repaints, footer updates |
| `[BTN]` | Button press events |
| `[LOOP]` | WiFi / power state changes detected in loop() |

Typical healthy boot sequence:
```
=== Powerup booting ===
[CFG]  Loaded: tz=IST-5:30  alert=5m  tg_token=(set)
[ADC]  Initialised. Calibration: Default Vref
[PWR]  Init  4.87V  100%  → Mains
[TIME] NVS restored: epoch=1744623512 + 3s elapsed
[WiFi] Attempting connection to stored credentials...
[WiFi] Connected — IP: 192.168.1.42
[TIME] Starting NTP sync...
[TIME] Synced (attempt 2): Fri Apr 14 10:45:32 2026
[TG]   Bot verified — alerts and commands active.
[DISP] drawAll: src=Mains  v=4.87V  pct=100%
=== Entering loop() ===
```

---

## Feature Roadmap

| # | Feature | Status |
|---|---|---|
| 1 | Captive portal WiFi setup (Powerup-Sarasiruha) | ✅ Done |
| 2 | NTP time sync + NVS fallback + 8h resync | ✅ Done |
| 3 | Telegram alerts (power off / restored / extended) | ✅ Done |
| 3a | Telegram inbound commands (status, voltage, hi) | ✅ Done |
| 3b | Telegram retry queue for failed sends | ✅ Done |
| — | Multi-recipient: Telegram group chat (no code needed) | ✅ Documented above |
| — | Multi-recipient: /subscribe self-service per user | 🔲 Optional enhancement |
| — | TP4054 CHRG pin hardware detection | 🔲 Needs board multimeter check |
| — | LiPo discharge curve lookup table (better % accuracy) | 🔲 Optional refinement |
| — | OTA firmware update | 🔲 Add `ArduinoOTA` env to platformio.ini |
| — | Telegram /setalert command (change threshold remotely) | 🔲 Future |
