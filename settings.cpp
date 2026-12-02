// The settings in flash (NVS), one JSON text. Updates keep them.
#include <ArduinoJson.h>
#include <Preferences.h>

#include "app.h"

static const char *SPACE = "settings";
static const char *KEY = "json";

Settings settings;

void settingsLoad() {
  settingsDefaults(settings);
  Preferences prefs;
  if (!prefs.begin(SPACE, true)) return;  // nothing saved yet
  const String json = prefs.getString(KEY, "");
  prefs.end();
  JsonDocument doc;
  if (json.length() == 0 || deserializeJson(doc, json)) return;
  for (size_t i = 0; i < FIELD_COUNT; i++) {
    const Field &f = FIELDS[i];
    JsonVariantConst value = doc[f.key];
    if (value.isNull()) continue;
    if (f.kind == FIELD_ROLE) {
      settings.slave = strcmp(value | "", "slave") == 0;
    } else if (f.kind == FIELD_NUMBER) {
      const uint32_t number = value.as<uint32_t>();
      if (number >= f.low && number <= f.high) fieldNumber(settings, f) = number;
    } else {
      strlcpy(fieldText(settings, f), value | "", f.size);
    }
  }
}

bool settingsStore(const Settings &s) {
  JsonDocument doc;
  for (size_t i = 0; i < FIELD_COUNT; i++) {
    const Field &f = FIELDS[i];
    if (f.kind == FIELD_ROLE) doc[f.key] = s.slave ? "slave" : "master";
    else if (f.kind == FIELD_NUMBER) doc[f.key] = fieldNumber(s, f);
    else doc[f.key] = fieldText(s, f);
  }
  String json;
  serializeJson(doc, json);
  Preferences prefs;
  if (!prefs.begin(SPACE, false)) return false;
  const bool stored = prefs.putString(KEY, json) == json.length();
  prefs.end();
  return stored;
}

// Only the settings: what was published today stays known.
void settingsClear() {
  Preferences prefs;
  if (prefs.begin(SPACE, false)) {
    prefs.clear();
    prefs.end();
  }
}
