#include "settings.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static constexpr uint32_t SETTINGS_MAGIC = 0x53544305u;  // "STC\x05"

static int32_t clampI(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : (v > hi ? hi : v); }
static uint32_t clampU(uint32_t v, uint32_t lo, uint32_t hi) { return v < lo ? lo : (v > hi ? hi : v); }

void AppSettings::resetDefaults() {
  *this = AppSettings();
  snprintf(dspPrefix, sizeof dspPrefix, "%s", cfg::DSP_NAME_PREFIX);
}

void AppSettings::clamp() {
  enabledModes &= 0x0Fu;
  if (!enabledModes) enabledModes = sixten::MODE_MASTER;
  uint8_t seen = 0;
  bool okOrder = true;
  for (int i = 0; i < 4; ++i) {
    if (modeOrder[i] > 3) { okOrder = false; break; }
    seen |= (uint8_t)(1u << modeOrder[i]);
  }
  if (!okOrder || seen != 0x0Fu) {
    for (int i = 0; i < 4; ++i) modeOrder[i] = (uint8_t)i;
  }
  subChMask &= 0x0FFFu;
  if (!subChMask) subChMask = (1u << 8) | (1u << 9);
  if (mediaTransport > MEDIA_BOTH) mediaTransport = MEDIA_USB;
  if (mediaLongAction > 2) mediaLongAction = 0;
  bleName[sizeof(bleName) - 1] = 0;
  if (!bleName[0]) snprintf(bleName, sizeof bleName, "SixTen Dial");

  masterMaxDb = (int8_t)clampI(masterMaxDb, -20, 6);
  subMaxDb = (int8_t)clampI(subMaxDb, -20, 6);
  if (stepCdb != 50 && stepCdb != 100 && stepCdb != 200) stepCdb = 100;
  jumpConfirmDb = (uint8_t)clampU(jumpConfirmDb, 0, 20);
  jumpConfirmTimeoutMs = (uint16_t)clampU(jumpConfirmTimeoutMs, 1000, 15000);

  if (dimIdleMs > 3600000u) dimIdleMs = 3600000u;
  if (screenOffMs > 3600000u) screenOffMs = 3600000u;
  brightness = (uint8_t)clampU(brightness, 10, 255);
  brightnessDim = (uint8_t)clampU(brightnessDim, 5, 255);
  if (modeReturnMs > 600000u) modeReturnMs = 600000u;
  if (disconnectIdleMs > 3600000u) disconnectIdleMs = 3600000u;
  if (sleepIdleMs > 3600000u) sleepIdleMs = 3600000u;
  if (sleepStyle > 1) sleepStyle = 0;

  if (voltagePos > VPOS_UNDER) voltagePos = VPOS_BOTTOM;
  if (voltageSize > VSIZE_LARGE) voltageSize = VSIZE_SMALL;
  if (voltageWarnCv > 2000) voltageWarnCv = 1180;
  voltagePollMs = (uint16_t)clampU(voltagePollMs, 2000, 60000);

  colBg &= 0xFFFFFFu;
  colFg &= 0xFFFFFFu;
  colTrack &= 0xFFFFFFu;
  colMaster &= 0xFFFFFFu;
  colSub &= 0xFFFFFFu;
  colMem &= 0xFFFFFFu;
  colMedia &= 0xFFFFFFu;
  colVoltage &= 0xFFFFFFu;
  colStatus &= 0xFFFFFFu;

  encoderCounts = (encoderCounts == 2) ? 2 : 4;
  tapGapMs = (uint16_t)clampU(tapGapMs, 150, 800);
  longPressMs = (uint16_t)clampU(longPressMs, 300, 2000);

  for (int i = 0; i < sixten::NUM_MEMORIES; ++i) {
    memNames[i][sixten::PRESET_NAME_LEN] = 0;
  }

  dspPrefix[sizeof(dspPrefix) - 1] = 0;
  if (!dspPrefix[0]) snprintf(dspPrefix, sizeof dspPrefix, "Car Music");
  scanMs = (uint16_t)clampU(scanMs, 1000, 10000);
  bleConnectTimeoutMs = (uint16_t)clampU(bleConnectTimeoutMs, 2000, 15000);
  linkConnectTimeoutMs = (uint16_t)clampU(linkConnectTimeoutMs, 5000, 30000);
}

void AppSettings::load(Preferences& p) {
  resetDefaults();
  if (p.getUInt("cfg_magic", 0) == SETTINGS_MAGIC) {
    size_t len = p.getBytesLength("cfg_blob");
    if (len == sizeof(AppSettings)) {
      AppSettings tmp;
      if (p.getBytes("cfg_blob", &tmp, sizeof(AppSettings)) == sizeof(AppSettings)) {
        *this = tmp;
      }
    } else if (len > 0 && len < sizeof(AppSettings)) {
      // Backwards-compatible migration when new fields are appended
      AppSettings tmp;
      tmp.resetDefaults();
      p.getBytes("cfg_blob", &tmp, len);
      *this = tmp;
    }
  }
  // Load custom memory names stored under their own NVS key
  if (p.getBytesLength("mem_names") == sizeof(memNames)) {
    p.getBytes("mem_names", memNames, sizeof(memNames));
  }
  if (p.isKey("col_status")) {
    colStatus = p.getUInt("col_status", colStatus);
  }
  clamp();
}

void AppSettings::save(Preferences& p) const {
  AppSettings copy = *this;
  copy.clamp();
  p.putBytes("cfg_blob", &copy, sizeof(AppSettings));
  p.putBytes("mem_names", copy.memNames, sizeof(copy.memNames));
  p.putUInt("col_status", copy.colStatus);
  p.putUInt("cfg_magic", SETTINGS_MAGIC);
}

sixten::RemoteConfig AppSettings::toRemoteConfig() const {
  sixten::RemoteConfig rc;
  rc.masterMaxCdb = (int16_t)((int)masterMaxDb * 100);
  rc.subMaxCdb = (int16_t)((int)subMaxDb * 100);
  rc.stepCdb = (int16_t)stepCdb;
  rc.jumpConfirmCdb = (int16_t)((int)jumpConfirmDb * 100);
  rc.jumpConfirmTimeoutMs = jumpConfirmTimeoutMs;
  rc.disconnectIdleMs = disconnectIdleMs;
  rc.tapCycles = tapCycles;
  rc.memoryIdleReturnMs = modeReturnMs;
  rc.sleepIdleMs = sleepIdleMs;
  rc.sleepHardMs = sleepIdleMs ? (sleepIdleMs + 60000u) : cfg::SLEEP_HARD_MS;
  rc.subChMask = subChMask;
  rc.enabledModes = enabledModes;
  for (int i = 0; i < 4; ++i) rc.modeOrder[i] = modeOrder[i];
  rc.mediaLongAction = (sixten::MediaLongAction)mediaLongAction;
  rc.voltageEnabled = voltageEnabled;
  rc.voltagePollMs = voltagePollMs;
  return rc;
}

static void appendJsonStr(String& out, const char* s) {
  out += '"';
  for (const char* p = s; p && *p; ++p) {
    if (*p == '"' || *p == '\\') {
      out += '\\';
      out += *p;
    } else if ((uint8_t)*p >= 32) {
      out += *p;
    }
  }
  out += '"';
}

static void appendHexColor(String& out, uint32_t rgb) {
  char buf[10];
  snprintf(buf, sizeof buf, "\"#%06lX\"", (unsigned long)(rgb & 0xFFFFFFu));
  out += buf;
}

String AppSettings::toJson() const {
  String s;
  s.reserve(900);
  s += '{';
  s += "\"enabledModes\":"; s += (unsigned)enabledModes;
  s += ",\"modeOrder\":[";
  for (int i = 0; i < 4; ++i) {
    if (i) s += ',';
    s += (unsigned)modeOrder[i];
  }
  s += ']';
  s += ",\"subChMask\":"; s += (unsigned)subChMask;
  s += ",\"mediaTransport\":"; s += (unsigned)mediaTransport;
  s += ",\"mediaLongAction\":"; s += (unsigned)mediaLongAction;
  s += ",\"bleName\":"; appendJsonStr(s, bleName);

  s += ",\"masterMaxDb\":"; s += (int)masterMaxDb;
  s += ",\"subMaxDb\":"; s += (int)subMaxDb;
  s += ",\"stepCdb\":"; s += (unsigned)stepCdb;
  s += ",\"jumpConfirmDb\":"; s += (unsigned)jumpConfirmDb;
  s += ",\"jumpConfirmTimeoutMs\":"; s += (unsigned)jumpConfirmTimeoutMs;

  s += ",\"dimIdleMs\":"; s += (unsigned long)dimIdleMs;
  s += ",\"screenOffMs\":"; s += (unsigned long)screenOffMs;
  s += ",\"screenAlwaysOn\":"; s += screenAlwaysOn ? "true" : "false";
  s += ",\"brightness\":"; s += (unsigned)brightness;
  s += ",\"brightnessDim\":"; s += (unsigned)brightnessDim;
  s += ",\"modeReturnMs\":"; s += (unsigned long)modeReturnMs;
  s += ",\"disconnectIdleMs\":"; s += (unsigned long)disconnectIdleMs;
  s += ",\"sleepIdleMs\":"; s += (unsigned long)sleepIdleMs;
  s += ",\"sleepStyle\":"; s += (unsigned)sleepStyle;

  s += ",\"voltageEnabled\":"; s += voltageEnabled ? "true" : "false";
  s += ",\"voltagePos\":"; s += (unsigned)voltagePos;
  s += ",\"voltageSize\":"; s += (unsigned)voltageSize;
  s += ",\"voltageWarnCv\":"; s += (unsigned)voltageWarnCv;
  s += ",\"voltagePollMs\":"; s += (unsigned)voltagePollMs;

  s += ",\"colBg\":"; appendHexColor(s, colBg);
  s += ",\"colFg\":"; appendHexColor(s, colFg);
  s += ",\"colTrack\":"; appendHexColor(s, colTrack);
  s += ",\"colMaster\":"; appendHexColor(s, colMaster);
  s += ",\"colSub\":"; appendHexColor(s, colSub);
  s += ",\"colMem\":"; appendHexColor(s, colMem);
  s += ",\"colMedia\":"; appendHexColor(s, colMedia);
  s += ",\"colVoltage\":"; appendHexColor(s, colVoltage);
  s += ",\"colStatus\":"; appendHexColor(s, colStatus);

  s += ",\"beep\":"; s += beep ? "true" : "false";
  s += ",\"beepVolume\":"; s += (unsigned)beepVolume;
  s += ",\"encoderReverse\":"; s += encoderReverse ? "true" : "false";
  s += ",\"encoderCounts\":"; s += (unsigned)encoderCounts;
  s += ",\"touchTaps\":"; s += touchTaps ? "true" : "false";
  s += ",\"tapCycles\":"; s += tapCycles ? "true" : "false";
  s += ",\"tapGapMs\":"; s += (unsigned)tapGapMs;
  s += ",\"longPressMs\":"; s += (unsigned)longPressMs;

  s += ",\"memNames\":[";
  for (int i = 0; i < sixten::NUM_MEMORIES; ++i) {
    if (i) s += ',';
    appendJsonStr(s, memNames[i]);
  }
  s += ']';

  s += ",\"dspPrefix\":"; appendJsonStr(s, dspPrefix);
  {
    char pbuf[10];
    if (allowedProid == sixten::PROID_AUTO) snprintf(pbuf, sizeof pbuf, "\"AUTO\"");
    else snprintf(pbuf, sizeof pbuf, "\"%04X\"", (unsigned)allowedProid);
    s += ",\"allowedProid\":"; s += pbuf;
  }
  s += ",\"scanMs\":"; s += (unsigned)scanMs;
  s += ",\"bleConnectTimeoutMs\":"; s += (unsigned)bleConnectTimeoutMs;
  s += ",\"linkConnectTimeoutMs\":"; s += (unsigned)linkConnectTimeoutMs;
  s += '}';
  return s;
}

// ---- lightweight JSON value extractors ----

static const char* findKey(const char* json, const char* key) {
  char pat[40];
  snprintf(pat, sizeof pat, "\"%s\"", key);
  size_t plen = strlen(pat);
  const char* p = json;
  while ((p = strstr(p, pat)) != nullptr) {
    const char* q = p + plen;
    while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') ++q;
    if (*q == ':') {
      ++q;
      while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') ++q;
      return q;
    }
    p += plen;
  }
  return nullptr;
}

static bool getInt(const char* json, const char* key, long& out) {
  const char* v = findKey(json, key);
  if (!v || (*v != '-' && !isdigit((unsigned char)*v))) return false;
  char* end = nullptr;
  long x = strtol(v, &end, 10);
  if (end == v) return false;
  out = x;
  return true;
}

static bool getBool(const char* json, const char* key, bool& out) {
  const char* v = findKey(json, key);
  if (!v) return false;
  if (strncmp(v, "true", 4) == 0) { out = true; return true; }
  if (strncmp(v, "false", 5) == 0) { out = false; return true; }
  if (*v == '1') { out = true; return true; }
  if (*v == '0') { out = false; return true; }
  return false;
}

static bool getStr(const char* json, const char* key, char* out, size_t cap) {
  const char* v = findKey(json, key);
  if (!v || *v != '"') return false;
  ++v;
  size_t i = 0;
  while (*v && *v != '"') {
    if (*v == '\\' && v[1]) ++v;
    if (i + 1 < cap) out[i++] = *v;
    ++v;
  }
  out[i] = 0;
  return true;
}

static bool getColor(const char* json, const char* key, uint32_t& out) {
  char buf[16];
  if (getStr(json, key, buf, sizeof buf)) {
    const char* s = buf;
    if (*s == '#') ++s;
    if (strlen(s) == 6) {
      char* end = nullptr;
      unsigned long x = strtoul(s, &end, 16);
      if (end && *end == 0) {
        out = (uint32_t)(x & 0xFFFFFFu);
        return true;
      }
    }
  }
  long x = 0;
  if (getInt(json, key, x)) {
    out = (uint32_t)(x & 0xFFFFFFu);
    return true;
  }
  return false;
}

bool AppSettings::applyJson(const String& json) {
  const char* j = json.c_str();
  long v = 0;
  bool b = false;

  if (getInt(j, "enabledModes", v)) enabledModes = (uint8_t)v;
  if (const char* arr = findKey(j, "modeOrder")) {
    if (*arr == '[') {
      ++arr;
      uint8_t parsed[4] = {0, 1, 2, 3};
      int idx = 0;
      while (*arr && *arr != ']' && idx < 4) {
        while (*arr == ' ' || *arr == ',' || *arr == '\t') ++arr;
        if (!isdigit((unsigned char)*arr)) break;
        char* end = nullptr;
        long x = strtol(arr, &end, 10);
        if (end == arr) break;
        parsed[idx++] = (uint8_t)x;
        arr = end;
      }
      if (idx == 4) {
        for (int i = 0; i < 4; ++i) modeOrder[i] = parsed[i];
      }
    }
  }
  if (getInt(j, "subChMask", v)) subChMask = (uint16_t)v;
  if (getInt(j, "mediaTransport", v)) mediaTransport = (uint8_t)v;
  if (getInt(j, "mediaLongAction", v)) mediaLongAction = (uint8_t)v;
  getStr(j, "bleName", bleName, sizeof bleName);

  if (getInt(j, "masterMaxDb", v)) masterMaxDb = (int8_t)v;
  if (getInt(j, "subMaxDb", v)) subMaxDb = (int8_t)v;
  if (getInt(j, "stepCdb", v)) stepCdb = (uint16_t)v;
  if (getInt(j, "jumpConfirmDb", v)) jumpConfirmDb = (uint8_t)v;
  if (getInt(j, "jumpConfirmTimeoutMs", v)) jumpConfirmTimeoutMs = (uint16_t)v;

  if (getInt(j, "dimIdleMs", v)) dimIdleMs = (uint32_t)(v < 0 ? 0 : v);
  if (getInt(j, "screenOffMs", v)) screenOffMs = (uint32_t)(v < 0 ? 0 : v);
  if (getBool(j, "screenAlwaysOn", b)) screenAlwaysOn = b;
  if (getInt(j, "brightness", v)) brightness = (uint8_t)v;
  if (getInt(j, "brightnessDim", v)) brightnessDim = (uint8_t)v;
  if (getInt(j, "modeReturnMs", v)) modeReturnMs = (uint32_t)(v < 0 ? 0 : v);
  if (getInt(j, "disconnectIdleMs", v)) disconnectIdleMs = (uint32_t)(v < 0 ? 0 : v);
  if (getInt(j, "sleepIdleMs", v)) sleepIdleMs = (uint32_t)(v < 0 ? 0 : v);
  if (getInt(j, "sleepStyle", v)) sleepStyle = (uint8_t)v;

  if (getBool(j, "voltageEnabled", b)) voltageEnabled = b;
  if (getInt(j, "voltagePos", v)) voltagePos = (uint8_t)v;
  if (getInt(j, "voltageSize", v)) voltageSize = (uint8_t)v;
  if (getInt(j, "voltageWarnCv", v)) voltageWarnCv = (uint16_t)(v < 0 ? 0 : v);
  if (getInt(j, "voltagePollMs", v)) voltagePollMs = (uint16_t)v;

  getColor(j, "colBg", colBg);
  getColor(j, "colFg", colFg);
  getColor(j, "colTrack", colTrack);
  getColor(j, "colMaster", colMaster);
  getColor(j, "colSub", colSub);
  getColor(j, "colMem", colMem);
  getColor(j, "colMedia", colMedia);
  getColor(j, "colVoltage", colVoltage);
  getColor(j, "colStatus", colStatus);

  if (getBool(j, "beep", b)) beep = b;
  if (getInt(j, "beepVolume", v)) beepVolume = (uint8_t)clampI(v, 0, 255);
  if (getBool(j, "encoderReverse", b)) encoderReverse = b;
  if (getInt(j, "encoderCounts", v)) encoderCounts = (uint8_t)v;
  if (getBool(j, "touchTaps", b)) touchTaps = b;
  if (getBool(j, "tapCycles", b)) tapCycles = b;
  if (getInt(j, "tapGapMs", v)) tapGapMs = (uint16_t)v;
  if (getInt(j, "longPressMs", v)) longPressMs = (uint16_t)v;

  if (const char* arr = findKey(j, "memNames")) {
    if (*arr == '[') {
      ++arr;
      int idx = 0;
      while (*arr && *arr != ']' && idx < sixten::NUM_MEMORIES) {
        while (*arr == ' ' || *arr == ',' || *arr == '\t') ++arr;
        if (*arr != '"') break;
        ++arr;
        size_t k = 0;
        while (*arr && *arr != '"') {
          if (*arr == '\\' && arr[1]) ++arr;
          if (k < sixten::PRESET_NAME_LEN) memNames[idx][k++] = *arr;
          ++arr;
        }
        memNames[idx][k] = 0;
        if (*arr == '"') ++arr;
        ++idx;
      }
    }
  }

  getStr(j, "dspPrefix", dspPrefix, sizeof dspPrefix);
  {
    char pbuf[16];
    if (getStr(j, "allowedProid", pbuf, sizeof pbuf)) {
      const char* p = pbuf;
      if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) p += 2;
      if (strcasecmp(p, "AUTO") == 0) {
        allowedProid = sixten::PROID_AUTO;
      } else if (!p[0]) {
        allowedProid = 0;
      } else {
        char* end = nullptr;
        unsigned long x = strtoul(p, &end, 16);
        if (end && *end == 0 && x <= 0xFFFFu) allowedProid = (uint16_t)x;
      }
    } else if (getInt(j, "allowedProid", v)) {
      allowedProid = (uint16_t)clampI(v, 0, 0xFFFF);
    }
  }
  if (getInt(j, "scanMs", v)) scanMs = (uint16_t)v;
  if (getInt(j, "bleConnectTimeoutMs", v)) bleConnectTimeoutMs = (uint16_t)v;
  if (getInt(j, "linkConnectTimeoutMs", v)) linkConnectTimeoutMs = (uint16_t)v;

  clamp();
  return true;
}
