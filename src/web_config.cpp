#include "web_config.h"

#include <esp32-hal-tinyusb.h>
#include <string.h>

static constexpr const char* FW_VERSION = "2.0.0";

static void appendEsc(String& out, const char* s) {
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

static bool extractStr(const char* j, const char* key, char* out, size_t cap) {
  char pat[32];
  snprintf(pat, sizeof pat, "\"%s\"", key);
  const char* p = strstr(j, pat);
  if (!p) return false;
  p += strlen(pat);
  while (*p == ' ' || *p == '\t' || *p == ':') ++p;
  if (*p != '"') return false;
  ++p;
  size_t i = 0;
  while (*p && *p != '"') {
    if (*p == '\\' && p[1]) ++p;
    if (i + 1 < cap) out[i++] = *p;
    ++p;
  }
  out[i] = 0;
  return true;
}

static bool extractLong(const char* j, const char* key, long& out) {
  char pat[32];
  snprintf(pat, sizeof pat, "\"%s\"", key);
  const char* p = strstr(j, pat);
  if (!p) return false;
  p += strlen(pat);
  while (*p == ' ' || *p == '\t' || *p == ':') ++p;
  char* end = nullptr;
  long v = strtol(p, &end, 10);
  if (end == p) return false;
  out = v;
  return true;
}

static bool extractBool(const char* j, const char* key, bool& out) {
  char pat[32];
  snprintf(pat, sizeof pat, "\"%s\"", key);
  const char* p = strstr(j, pat);
  if (!p) return false;
  p += strlen(pat);
  while (*p == ' ' || *p == '\t' || *p == ':') ++p;
  if (strncmp(p, "true", 4) == 0) { out = true; return true; }
  if (strncmp(p, "false", 5) == 0) { out = false; return true; }
  return false;
}

void WebConfig::begin(AppSettings* settings, Preferences* prefs, BleTransport* ble,
                      WebConfigCallbacks* cb) {
  cfg_ = settings;
  prefs_ = prefs;
  ble_ = ble;
  cb_ = cb;
  rxBuf_.reserve(1536);
}

void WebConfig::sendResp(const String& json) {
  Serial.print("@CFG ");
  Serial.println(json);
  Serial.flush();
}

void WebConfig::sendHello(const char* cmdName) {
  String s;
  s.reserve(1200);
  s += "{\"ok\":true,\"cmd\":"; appendEsc(s, cmdName);
  s += ",\"fw\":"; appendEsc(s, FW_VERSION);
  s += ",\"configMode\":"; s += active_ ? "true" : "false";
  s += ",\"dspAddr\":"; appendEsc(s, ble_ ? ble_->savedAddress() : "");
  s += ",\"dspType\":"; s += ble_ ? (unsigned)ble_->savedType() : 0u;
  s += ",\"bonds\":"; s += BleHid::bondCount();
  s += ",\"settings\":"; s += cfg_->toJson();
  s += '}';
  sendResp(s);
}

void WebConfig::forceExit() {
  if (!active_) return;
  active_ = false;
  bool restart = needBleRestart_;
  needBleRestart_ = false;
  sendResp("{\"ok\":true,\"cmd\":\"exit\",\"reason\":\"button\"}");
  if (cb_) cb_->onExitConfig(restart);
}

void WebConfig::poll() {
  while (Serial.available() > 0) {
    int ch = Serial.read();
    if (ch < 0) break;
    if (ch == '\r') continue;
    if (ch == '\n') {
      String line = rxBuf_;
      rxBuf_ = "";
      line.trim();
      if (line.length() > 0 && line[0] == '{') handleLine(line);
    } else if (rxBuf_.length() < 2048) {
      rxBuf_ += (char)ch;
    }
  }
}

void WebConfig::handleLine(const String& line) {
  char cmd[24] = "";
  if (!extractStr(line.c_str(), "cmd", cmd, sizeof cmd)) return;

  if (strcmp(cmd, "hello") == 0) {
    if (!active_) {
      active_ = true;
      needBleRestart_ = false;
      if (cb_) cb_->onEnterConfig();
    }
    sendHello("hello");
    return;
  }

  if (strcmp(cmd, "ping") == 0) {
    sendResp("{\"ok\":true,\"cmd\":\"ping\"}");
    return;
  }

  if (strcmp(cmd, "get") == 0) {
    sendHello("get");
    return;
  }

  if (strcmp(cmd, "set") == 0) {
    if (!active_) {
      active_ = true;
      if (cb_) cb_->onEnterConfig();
    }
    char oldName[24];
    snprintf(oldName, sizeof oldName, "%s", cfg_->bleName);
    bool oldBleHid = (cfg_->enabledModes & sixten::MODE_MEDIA) && (cfg_->mediaTransport != MEDIA_USB);

    cfg_->applyJson(line);
    cfg_->save(*prefs_);

    bool newBleHid = (cfg_->enabledModes & sixten::MODE_MEDIA) && (cfg_->mediaTransport != MEDIA_USB);
    bool bleChanged = (strcmp(oldName, cfg_->bleName) != 0) || (oldBleHid != newBleHid);
    if (bleChanged) needBleRestart_ = true;
    if (cb_) cb_->onSettingsChanged(bleChanged);
    sendHello("set");
    return;
  }

  if (strcmp(cmd, "reset") == 0) {
    if (!active_) {
      active_ = true;
      if (cb_) cb_->onEnterConfig();
    }
    cfg_->resetDefaults();
    cfg_->save(*prefs_);
    needBleRestart_ = true;
    if (cb_) cb_->onSettingsChanged(true);
    sendHello("reset");
    return;
  }

  if (strcmp(cmd, "scan") == 0) {
    if (!active_) {
      active_ = true;
      if (cb_) cb_->onEnterConfig();
    }
    long ms = cfg_->scanMs;
    bool all = false;
    extractLong(line.c_str(), "ms", ms);
    extractBool(line.c_str(), "all", all);
    if (cb_) cb_->onConfigStatus("CONFIG MODE", "Scanning BLE...");
    auto devs = ble_->scanNearby((uint32_t)ms, all);
    if (cb_) cb_->onConfigStatus("CONFIG MODE", "USB Connected");

    String s;
    s.reserve(256 + devs.size() * 96);
    s += "{\"ok\":true,\"cmd\":\"scan\",\"devices\":[";
    for (size_t i = 0; i < devs.size(); ++i) {
      if (i) s += ',';
      const auto& d = devs[i];
      s += "{\"name\":"; appendEsc(s, d.name);
      s += ",\"addr\":"; appendEsc(s, d.addr);
      s += ",\"type\":"; s += (unsigned)d.addrType;
      s += ",\"rssi\":"; s += d.rssi;
      s += ",\"ae30\":"; s += d.hasAe30 ? "true" : "false";
      s += ",\"match\":"; s += (d.hasAe30 || d.nameMatch) ? "true" : "false";
      s += '}';
    }
    s += "]}";
    sendResp(s);
    return;
  }

  if (strcmp(cmd, "set_dsp") == 0) {
    char addr[24] = "";
    long type = 0;
    if (!extractStr(line.c_str(), "addr", addr, sizeof addr) || !addr[0]) {
      sendResp("{\"ok\":false,\"cmd\":\"set_dsp\",\"error\":\"missing addr\"}");
      return;
    }
    extractLong(line.c_str(), "type", type);
    prefs_->putString("addr", addr);
    prefs_->putUChar("atype", (uint8_t)type);
    ble_->setSaved(addr, (uint8_t)type);
    sendHello("set_dsp");
    return;
  }

  if (strcmp(cmd, "forget_dsp") == 0) {
    prefs_->remove("addr");
    prefs_->remove("atype");
    ble_->setSaved("", 0);
    sendHello("forget_dsp");
    return;
  }

  if (strcmp(cmd, "test_dsp") == 0) {
    if (!active_) {
      active_ = true;
      if (cb_) cb_->onEnterConfig();
    }
    char addr[24] = "";
    long type = 0;
    if (!extractStr(line.c_str(), "addr", addr, sizeof addr) || !addr[0]) {
      snprintf(addr, sizeof addr, "%s", ble_->savedAddress());
      type = ble_->savedType();
    } else {
      extractLong(line.c_str(), "type", type);
    }
    if (!addr[0]) {
      sendResp("{\"ok\":false,\"cmd\":\"test_dsp\",\"error\":\"No DSP selected\"}");
      return;
    }
    if (cb_) cb_->onConfigStatus("CONFIG MODE", "Testing DSP...");
    DspTestResult r =
        ble_->testConnectDsp(addr, (uint8_t)type, cfg_->allowedProid, cfg_->bleConnectTimeoutMs);
    if (cb_) cb_->onConfigStatus("CONFIG MODE", "USB Connected");

    String s;
    s.reserve(256);
    s += "{\"ok\":"; s += r.ok ? "true" : "false";
    s += ",\"cmd\":\"test_dsp\"";
    if (!r.ok) {
      s += ",\"error\":"; appendEsc(s, r.error);
    } else {
      char pro[8], fw[16];
      snprintf(pro, sizeof pro, "%04X", (unsigned)r.proid);
      snprintf(fw, sizeof fw, "%u.%u.%u", r.fw[0], r.fw[1], r.fw[2]);
      s += ",\"proid\":"; appendEsc(s, pro);
      s += ",\"fw\":"; appendEsc(s, fw);
      if (r.voltageOk) { s += ",\"voltageCv\":"; s += (unsigned)r.voltageCv; }
      if (r.masterOk) {
        s += ",\"masterCdb\":"; s += (int)r.masterCdb;
        s += ",\"masterMute\":"; s += r.masterMute ? "true" : "false";
      }
      if (r.namesOk) {
        s += ",\"dspNames\":[";
        for (int i = 0; i < sixten::NUM_MEMORIES; ++i) {
          if (i) s += ',';
          appendEsc(s, r.dspNames[i]);
        }
        s += ']';
      }
    }
    s += '}';
    sendResp(s);
    return;
  }

  if (strcmp(cmd, "clear_bonds") == 0) {
    BleHid::clearBonds();
    needBleRestart_ = true;
    sendHello("clear_bonds");
    return;
  }

  if (strcmp(cmd, "bootloader") == 0) {
    if (cb_) cb_->onConfigStatus("BOOTLOADER", "Ready to flash");
    sendResp("{\"ok\":true,\"cmd\":\"bootloader\"}");
    delay(200);
    usb_persist_restart(RESTART_BOOTLOADER);
    return;
  }

  if (strcmp(cmd, "exit") == 0) {
    bool wasActive = active_;
    active_ = false;
    bool restart = needBleRestart_;
    needBleRestart_ = false;
    sendResp("{\"ok\":true,\"cmd\":\"exit\"}");
    if (wasActive && cb_) cb_->onExitConfig(restart);
    return;
  }

  sendResp("{\"ok\":false,\"error\":\"unknown cmd\"}");
}
