// =============================================================================
// app_config.cpp — Persistent configuration via ESP32 Preferences (NVS)
// =============================================================================

#include "app_config.h"
#include <Preferences.h>

#define NVS_NS "powerup"   // NVS namespace

static Preferences prefs;
static bool s_loaded = false;

// In-memory cache (avoids repeated NVS reads)
static char s_tgToken  [CFG_MAX_TG_TOKEN]  = CFG_DEFAULT_TG_TOKEN;
static char s_tgChatId [CFG_MAX_TG_CHATID] = CFG_DEFAULT_TG_CHATID;
static char s_timezone [CFG_MAX_TIMEZONE]  = CFG_DEFAULT_TIMEZONE;
static uint8_t s_alertMins = CFG_DEFAULT_ALERT_MINS;

// -----------------------------------------------------------------------------

void configLoad() {
    prefs.begin(NVS_NS, true);   // read-only

    prefs.getString("tg_token",   s_tgToken,   sizeof(s_tgToken));
    prefs.getString("tg_chatid",  s_tgChatId,  sizeof(s_tgChatId));
    prefs.getString("timezone",   s_timezone,  sizeof(s_timezone));
    s_alertMins = (uint8_t)prefs.getUInt("alert_mins", CFG_DEFAULT_ALERT_MINS);

    // Ensure defaults if NVS was empty
    if (strlen(s_timezone) == 0) strlcpy(s_timezone, CFG_DEFAULT_TIMEZONE, sizeof(s_timezone));
    if (s_alertMins == 0) s_alertMins = CFG_DEFAULT_ALERT_MINS;

    prefs.end();
    s_loaded = true;

    Serial.printf("[CFG] Loaded: tz=%s  alert=%dm  tg_token=%s\n",
                  s_timezone,
                  s_alertMins,
                  strlen(s_tgToken) > 0 ? "(set)" : "(not set)");
}

void configSave(const char* tgToken,
                const char* tgChatId,
                uint8_t     alertMins,
                const char* timezone) {

    // Update cache
    strlcpy(s_tgToken,  tgToken,  sizeof(s_tgToken));
    strlcpy(s_tgChatId, tgChatId, sizeof(s_tgChatId));
    strlcpy(s_timezone, (strlen(timezone) > 0) ? timezone : CFG_DEFAULT_TIMEZONE,
            sizeof(s_timezone));
    s_alertMins = (alertMins > 0) ? alertMins : CFG_DEFAULT_ALERT_MINS;

    // Persist
    prefs.begin(NVS_NS, false);   // read-write
    prefs.putString("tg_token",  s_tgToken);
    prefs.putString("tg_chatid", s_tgChatId);
    prefs.putString("timezone",  s_timezone);
    prefs.putUInt  ("alert_mins", s_alertMins);
    prefs.end();

    Serial.printf("[CFG] Saved: tz=%s  alert=%dm\n", s_timezone, s_alertMins);
}

const char* configGetTgToken()   { return s_tgToken;   }
const char* configGetTgChatId()  { return s_tgChatId;  }
uint8_t     configGetAlertMins() { return s_alertMins; }
const char* configGetTimezone()  { return s_timezone;  }
bool        configIsLoaded()     { return s_loaded;    }
