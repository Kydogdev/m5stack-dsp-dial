#include "ui.h"

#include <M5Unified.h>
#include <stdio.h>

using namespace sixten;

static M5Canvas canvas(&M5.Display);

// Fixed semantic colors (RGB565)
static constexpr uint16_t C_DIM = 0x7BEF;   // grey
static constexpr uint16_t C_OK = 0x07E0;
static constexpr uint16_t C_WARN = 0xFE00;  // amber
static constexpr uint16_t C_ERR = 0xF800;

static constexpr int CX = 120, CY = 120;
static constexpr float ARC_START = 135.0f, ARC_SWEEP = 270.0f;

void Ui::begin() {
  canvas.setColorDepth(16);
  ok_ = canvas.createSprite(240, 240) != nullptr;
  if (!ok_) {  // not enough RAM for 16-bit: fall back to 8-bit
    canvas.setColorDepth(8);
    ok_ = canvas.createSprite(240, 240) != nullptr;
  }
  canvas.setTextDatum(middle_center);
}

void Ui::blank() {
  if (ok_) {
    canvas.fillScreen(0x0000);
    canvas.pushSprite(0, 0);
  } else {
    M5.Display.fillScreen(0x0000);
  }
  lastHash_ = 0;
}

static void fmtDb(char* out, size_t n, int32_t cdb, bool plus = true) {
  int32_t a = cdb < 0 ? -cdb : cdb;
  const char* sign = cdb < 0 ? "-" : (plus && cdb > 0 ? "+" : "");
  if (a % 100 == 0) snprintf(out, n, "%s%ld", sign, (long)(a / 100));
  else snprintf(out, n, "%s%ld.%ld", sign, (long)(a / 100), (long)((a % 100) / 10));
}

static void fmtSubTitle(char* out, size_t n, uint16_t mask) {
  uint8_t chs[MAX_OUTPUTS];
  uint8_t cnt = 0;
  for (uint8_t i = 0; i < MAX_OUTPUTS; ++i)
    if (mask & (1u << i)) chs[cnt++] = i + 1;
  if (cnt == 1) snprintf(out, n, "SUB  CH%u", chs[0]);
  else if (cnt == 2) snprintf(out, n, "SUB  CH%u+%u", chs[0], chs[1]);
  else if (cnt > 2) snprintf(out, n, "SUB  %u CH", cnt);
  else snprintf(out, n, "SUB");
}

static void arc(float frac, uint16_t color, uint16_t track) {
  canvas.fillArc(CX, CY, 118, 106, ARC_START, ARC_START + ARC_SWEEP, track);
  if (frac > 0.005f) {
    if (frac > 1) frac = 1;
    canvas.fillArc(CX, CY, 118, 106, ARC_START, ARC_START + ARC_SWEEP * frac, color);
  }
}

void Ui::splash(const char* l1, const char* l2, uint16_t color, const char* l3) {
  if (!ok_) {
    M5.Display.fillScreen(0x0000);
    M5.Display.setTextDatum(middle_center);
    M5.Display.setFont(&fonts::DejaVu24);
    M5.Display.setTextColor(color, 0x0000);
    M5.Display.drawString(l1, CX, l2 ? CY - 20 : CY);
    if (l2) {
      M5.Display.setFont(&fonts::DejaVu18);
      M5.Display.drawString(l2, CX, CY + 14);
    }
    if (l3) {
      M5.Display.setFont(&fonts::DejaVu12);
      M5.Display.drawString(l3, CX, CY + 48);
    }
    return;
  }
  canvas.fillScreen(0x0000);
  canvas.setFont(&fonts::DejaVu24);
  canvas.setTextColor(color);
  canvas.drawString(l1, CX, l2 ? CY - 20 : CY);
  if (l2) {
    canvas.setFont(&fonts::DejaVu18);
    canvas.setTextColor(C_DIM);
    canvas.drawString(l2, CX, CY + 14);
  }
  if (l3) {
    canvas.setFont(&fonts::DejaVu12);
    canvas.setTextColor(0xBDF7);
    canvas.drawString(l3, CX, CY + 48);
  }
  canvas.pushSprite(0, 0);
  lastHash_ = 0;
}

void Ui::drawVoltage(const Remote& r, const AppSettings& s, bool allowUnder) {
  if (!s.voltageEnabled) return;
  char vbuf[16];
  uint16_t col = AppSettings::rgb565(s.colVoltage);
  if (r.voltageKnown()) {
    uint16_t cv = r.voltageCentiV();
    snprintf(vbuf, sizeof vbuf, "%u.%uV", (unsigned)(cv / 100), (unsigned)((cv % 100) / 10));
    if (s.voltageWarnCv > 0 && cv < s.voltageWarnCv) col = (cv + 60 < s.voltageWarnCv) ? C_ERR : C_WARN;
  } else {
    snprintf(vbuf, sizeof vbuf, "--.-V");
    col = C_DIM;
  }

  const lgfx::IFont* font = &fonts::DejaVu12;
  if (s.voltageSize == VSIZE_MEDIUM) font = &fonts::DejaVu18;
  else if (s.voltageSize == VSIZE_LARGE) font = &fonts::DejaVu24;

  int y = 218;
  if (s.voltagePos == VPOS_TOP) y = 68;
  else if (s.voltagePos == VPOS_UNDER) {
    if (!allowUnder) y = 218;  // fallback to bottom when Under Value is occupied (e.g. jump confirm / memory)
    else y = 158;
  } else {
    y = (s.voltageSize == VSIZE_LARGE) ? 215 : 219;
  }

  canvas.setFont(font);
  canvas.setTextColor(col);
  canvas.drawString(vbuf, CX, y);
}

void Ui::drawLevel(const Remote& r, const AppSettings& s, bool sub, uint32_t now) {
  const Level& lv = sub ? r.sub() : r.master();
  const RemoteConfig& c = r.config();
  uint16_t col = AppSettings::rgb565(sub ? s.colSub : s.colMaster);
  uint16_t fg = AppSettings::rgb565(s.colFg);
  uint16_t track = AppSettings::rgb565(s.colTrack);
  bool muted = !sub && r.masterMuted();
  bool unsent = sub ? r.subUnsent() : r.masterUnsent();

  canvas.setFont(&fonts::DejaVu18);
  canvas.setTextColor(col);
  char title[20];
  if (sub) fmtSubTitle(title, sizeof title, r.subChMask());
  else snprintf(title, sizeof title, "MASTER");
  canvas.drawString(title, CX, 46);

  char big[16];
  uint16_t bigCol = fg;
  const char* under = "dB";
  if (lv.hold) {
    fmtDb(big, sizeof big, lv.held);
    bigCol = C_WARN;
    under = "PRESS TO CONFIRM";
  } else if (!lv.known) {
    if (lv.target != lv.dev) {  // turned before the first read: a relative change
      fmtDb(big, sizeof big, lv.target - lv.dev);
      under = "dB pending";
      bigCol = C_DIM;
    } else {
      snprintf(big, sizeof big, "--");
      bigCol = C_DIM;
    }
  } else {
    fmtDb(big, sizeof big, lv.target);
    if (unsent) bigCol = 0xBDF7;  // light grey while not yet confirmed by the DSP
  }
  if (muted) bigCol = C_DIM;

  int32_t maxCdb = sub ? c.subMaxCdb : c.masterMaxCdb;
  if (lv.known && lv.dev > maxCdb) maxCdb = lv.dev;
  int32_t shown = lv.hold ? lv.held : lv.target;
  float frac = lv.known || lv.hold ? (float)(shown - c.minCdb) / (float)(maxCdb - c.minCdb) : 0.0f;
  arc(frac, muted ? C_ERR : (lv.hold ? C_WARN : col), track);

  canvas.setFont(&fonts::DejaVu72);
  canvas.setTextColor(bigCol);
  canvas.drawString(big, CX, 112);

  bool voltageUnder = s.voltageEnabled && s.voltagePos == VPOS_UNDER && !lv.hold;
  if (!voltageUnder) {
    canvas.setFont(lv.hold ? &fonts::DejaVu12 : &fonts::DejaVu18);
    canvas.setTextColor(lv.hold ? C_WARN : C_DIM);
    canvas.drawString(under, CX, 158);
  }

  bool topOccupied = false;
  if (muted) {
    topOccupied = true;
    bool blink = (now / 500) & 1;
    canvas.fillRoundRect(CX - 52, 68 - 12, 104, 24, 6, blink ? C_ERR : 0x8000);
    canvas.setFont(&fonts::DejaVu18);
    canvas.setTextColor(fg);
    canvas.drawString("MUTED", CX, 68);
  } else if (sub && lv.known && r.subOffset() != 0 && !(s.voltageEnabled && s.voltagePos == VPOS_TOP)) {
    topOccupied = true;
    char o[24], d[12];
    fmtDb(d, sizeof d, r.subOffset());
    uint8_t ch2 = 10;
    uint16_t mask = r.subChMask();
    uint8_t p = r.subPrimaryCh();
    for (uint8_t i = p + 1; i < MAX_OUTPUTS; ++i) {
      if (mask & (1u << i)) { ch2 = i + 1; break; }
    }
    snprintf(o, sizeof o, "CH%u %s", (unsigned)ch2, d);
    canvas.setFont(&fonts::DejaVu12);
    canvas.setTextColor(C_DIM);
    canvas.drawString(o, CX, 70);
  }

  if (s.voltageEnabled && !(s.voltagePos == VPOS_TOP && topOccupied)) {
    drawVoltage(r, s, !lv.hold);
  }
}

void Ui::drawMemory(const Remote& r, const AppSettings& s, uint32_t now) {
  uint16_t colMem = AppSettings::rgb565(s.colMem);
  uint16_t colStatus = AppSettings::rgb565(s.colStatus);
  uint16_t fg = AppSettings::rgb565(s.colFg);
  uint16_t track = AppSettings::rgb565(s.colTrack);

  canvas.setFont(&fonts::DejaVu18);
  canvas.setTextColor(colMem);
  canvas.drawString("MEMORY", CX, 46);
  // six segments around the arc; selected highlighted, current marked
  int sel = r.memorySel(), cur = r.memoryCurrent();
  float seg = ARC_SWEEP / NUM_MEMORIES;
  for (int i = 0; i < NUM_MEMORIES; ++i) {
    float a0 = ARC_START + seg * i + 2, a1 = ARC_START + seg * (i + 1) - 2;
    uint16_t col = i == sel ? colMem : (i == cur ? colStatus : track);
    canvas.fillArc(CX, CY, 118, i == sel ? 102 : 108, a0, a1, col);
  }
  char num[12];
  snprintf(num, sizeof num, "%d", sel + 1);
  canvas.setFont(&fonts::DejaVu72);
  canvas.setTextColor(fg);
  canvas.drawString(num, CX, 108);
  const char* custom = (sel >= 0 && sel < NUM_MEMORIES) ? s.memNames[sel] : "";
  const char* name = custom[0] ? custom : r.memoryName(sel);
  char label[32];
  if (name[0]) snprintf(label, sizeof label, "%s", name);
  else snprintf(label, sizeof label, "Memory %d", sel + 1);
  canvas.setFont(&fonts::DejaVu18);
  canvas.setTextColor(fg);
  canvas.drawString(label, CX, 152);

  canvas.setFont(&fonts::DejaVu12);
  if (r.memoryLoading()) {
    canvas.setTextColor(C_WARN);
    canvas.drawString("Loading...", CX, 70);
  } else if (r.memoryConfirming()) {
    bool blink = (now / 400) & 1;
    canvas.setTextColor(blink ? C_WARN : fg);
    canvas.drawString("TAP AGAIN TO LOAD", CX, 70);
  } else if (sel == cur) {
    canvas.setTextColor(colStatus);
    canvas.drawString("current", CX, 70);
  } else {
    canvas.setTextColor(C_DIM);
    canvas.drawString("tap to load", CX, 70);
  }

  if (s.voltageEnabled && s.voltagePos == VPOS_BOTTOM) drawVoltage(r, s, false);
}

void Ui::drawMedia(const Remote& r, const AppSettings& s, const UiExtras& ex, uint32_t now) {
  uint16_t col = AppSettings::rgb565(s.colMedia);
  uint16_t fg = AppSettings::rgb565(s.colFg);
  uint16_t track = AppSettings::rgb565(s.colTrack);

  bool useUsb = s.mediaTransport != MEDIA_BLE;
  bool useBle = s.mediaTransport != MEDIA_USB;
  bool usbOk = useUsb && ex.usbHidConnected;
  bool bleOk = useBle && ex.hidConnected;
  bool ready = usbOk || bleOk;

  canvas.fillArc(CX, CY, 118, 106, ARC_START, ARC_START + ARC_SWEEP, track);
  if (ready) {
    // Full glowing accent arc when ready, pulsing half-arc on volume turn
    if (ex.mediaPulseDir > 0)
      canvas.fillArc(CX, CY, 118, 104, 270.0f, ARC_START + ARC_SWEEP, col);
    else if (ex.mediaPulseDir < 0)
      canvas.fillArc(CX, CY, 118, 104, ARC_START, 270.0f, col);
    else
      canvas.fillArc(CX, CY, 118, 108, ARC_START, ARC_START + ARC_SWEEP, col);
  }

  canvas.setFont(&fonts::DejaVu18);
  canvas.setTextColor(col);
  canvas.drawString(s.mediaTransport == MEDIA_USB ? "USB MEDIA" : "ANDROID MEDIA", CX, 48);

  bool hasAct = ex.mediaAction && ex.mediaAction[0] && (int32_t)(now - ex.mediaActionUntil) < 0;
  if (hasAct) {
    bool wide = strlen(ex.mediaAction) > 6;
    canvas.setFont(wide ? &fonts::DejaVu24 : &fonts::DejaVu40);
    canvas.setTextColor(fg);
    canvas.drawString(ex.mediaAction, CX, 112);
  } else {
    canvas.setFont(&fonts::DejaVu24);
    canvas.setTextColor(ready ? fg : C_DIM);
    const char* idleBig = ready ? "VOLUME" : (s.mediaTransport == MEDIA_USB ? "USB HID" : "PAIR BT");
    canvas.drawString(idleBig, CX, 104);
    canvas.setFont(&fonts::DejaVu12);
    canvas.setTextColor(C_DIM);
    const char* idleSub = ready ? "Turn knob for volume"
                                : (s.mediaTransport == MEDIA_USB ? "Plug USB into Android/PC" : ex.hidName);
    canvas.drawString(idleSub, CX, 134);
  }

  const char* hint = (s.mediaLongAction == 0) ? "Hold: Play/Pause"
                     : (s.mediaLongAction == 1) ? "Hold: Media Mute"
                                                : "Hold: DSP Mute";
  if (!(s.voltageEnabled && s.voltagePos == VPOS_UNDER)) {
    canvas.setFont(&fonts::DejaVu12);
    canvas.setTextColor(C_DIM);
    canvas.drawString(hint, CX, 158);
  }

  // USB / BLE HID connection dot at status line
  canvas.setFont(&fonts::DejaVu18);
  const char* txt = "Waiting...";
  if (usbOk && bleOk) txt = "USB + BLE";
  else if (usbOk) txt = "USB Ready";
  else if (bleOk) txt = "BLE Ready";
  else if (s.mediaTransport == MEDIA_USB) txt = "Plug into USB";

  uint16_t scol = ready ? AppSettings::rgb565(s.colStatus) : C_WARN;
  int w = canvas.textWidth(txt);
  bool blink = !ready && ((now / 450) & 1);
  canvas.fillCircle(CX - w / 2 - 10, 184, 5, blink ? AppSettings::rgb565(s.colBg) : scol);
  canvas.setTextColor(scol);
  canvas.drawString(txt, CX + 6, 184);

  if (s.voltageEnabled && r.needsDsp()) drawVoltage(r, s, true);
}

void Ui::drawStatus(const Remote& r, const AppSettings& s, uint32_t now, int batteryPct) {
  Conn c = r.conn();
  uint16_t col = C_DIM;
  switch (c) {
    case Conn::Connected: col = AppSettings::rgb565(s.colStatus); break;
    case Conn::Connecting:
    case Conn::Reading: col = C_WARN; break;
    case Conn::NotFound:
    case Conn::Error:
    case Conn::Unsupported: col = C_ERR; break;
    default: break;
  }
  canvas.setFont(&fonts::DejaVu18);
  const char* txt = connName(c);
  int w = canvas.textWidth(txt);
  bool blink = (c == Conn::Connecting || c == Conn::Reading) && ((now / 400) & 1);
  canvas.fillCircle(CX - w / 2 - 10, 184, 5, blink ? AppSettings::rgb565(s.colBg) : col);
  canvas.setTextColor(col);
  canvas.drawString(txt, CX + 6, 184);

  const char* msg = r.message(now);
  const char* detail = r.connDetail();
  bool showBottomVolt = s.voltageEnabled && s.voltagePos == VPOS_BOTTOM;
  canvas.setFont(&fonts::DejaVu12);
  if (msg) {
    canvas.setTextColor(r.messageIsError() ? C_ERR : AppSettings::rgb565(s.colFg));
    canvas.drawString(msg, CX, showBottomVolt ? 201 : 205);
  } else if (detail && detail[0] && c != Conn::Connected) {
    canvas.setTextColor(c == Conn::Connecting ? C_DIM : C_ERR);
    canvas.drawString(detail, CX, showBottomVolt ? 201 : 205);
  } else if (c == Conn::NotFound || c == Conn::Error || c == Conn::Offline) {
    canvas.setTextColor(C_DIM);
    canvas.drawString("tap to retry", CX, showBottomVolt ? 201 : 205);
  }
  if (!showBottomVolt && batteryPct >= 0 && batteryPct <= 100) {
    char b[8];
    snprintf(b, sizeof b, "%d%%", batteryPct);
    canvas.setTextColor(batteryPct < 20 ? C_ERR : C_DIM);
    canvas.drawString(b, CX, 222);
  }
}

static uint32_t mix(uint32_t h, uint32_t v) { return (h ^ v) * 16777619u; }

void Ui::render(const Remote& r, const AppSettings& s, const UiExtras& ex, uint32_t now,
                int batteryPct, bool force) {
  if (!ok_) return;
  uint32_t h = 2166136261u;
  const Level& m = r.master();
  const Level& sb = r.sub();
  h = mix(h, (uint32_t)r.mode());
  h = mix(h, (uint32_t)r.conn());
  h = mix(h, (uint16_t)m.target | (uint32_t)(uint16_t)m.held << 16);
  h = mix(h, (uint16_t)sb.target | (uint32_t)(uint16_t)sb.held << 16);
  h = mix(h, m.known | m.hold << 1 | sb.known << 2 | sb.hold << 3 | r.masterMuted() << 4 |
                 r.masterUnsent() << 5 | r.subUnsent() << 6 | r.memoryConfirming() << 7 |
                 r.memoryLoading() << 8 | (uint32_t)(r.message(now) != nullptr) << 9 |
                 (uint32_t)ex.hidConnected << 10 | (uint32_t)r.voltageKnown() << 11 |
                 (uint32_t)ex.usbHidConnected << 12 | ((uint32_t)s.mediaTransport << 13));
  h = mix(h, (uint32_t)(r.memorySel() + 16 * (r.memoryCurrent() + 1)) | (uint32_t)(uint16_t)m.dev << 16);
  h = mix(h, (uint32_t)(uint16_t)sb.dev | (uint32_t)(uint16_t)r.subOffset() << 16);
  h = mix(h, (uint32_t)r.voltageCentiV() | ((uint32_t)s.subChMask << 16));
  h = mix(h, s.colBg ^ s.colFg ^ s.colTrack ^ s.colMaster ^ s.colSub ^ s.colMem ^ s.colMedia ^
                 s.colVoltage ^ s.colStatus);
  h = mix(h, (uint32_t)s.enabledModes | ((uint32_t)s.voltagePos << 8) | ((uint32_t)s.voltageSize << 12) |
                 ((uint32_t)s.voltageEnabled << 16));
  h = mix(h, (uint32_t)s.modeOrder[0] | ((uint32_t)s.modeOrder[1] << 4) |
                 ((uint32_t)s.modeOrder[2] << 8) | ((uint32_t)s.modeOrder[3] << 12));
  for (int i = 0; i < NUM_MEMORIES; ++i)
    for (const char* p = s.memNames[i]; *p; ++p) h = mix(h, (uint8_t)*p);
  bool hasAct = ex.mediaAction && ex.mediaAction[0] && (int32_t)(now - ex.mediaActionUntil) < 0;
  h = mix(h, (uint32_t)(hasAct ? ex.mediaAction[0] : 0) | ((uint32_t)(ex.mediaPulseDir + 2) << 8));
  const char* msg = r.message(now);
  for (const char* p = msg ? msg : r.connDetail(); p && *p; ++p) h = mix(h, (uint8_t)*p);
  h = mix(h, (uint32_t)batteryPct);
  bool mediaWaiting = r.mode() == Mode::Media &&
                      !((s.mediaTransport != MEDIA_BLE && ex.usbHidConnected) ||
                        (s.mediaTransport != MEDIA_USB && ex.hidConnected));
  bool blinking = r.conn() == Conn::Connecting || r.conn() == Conn::Reading || r.masterMuted() ||
                  r.memoryConfirming() || mediaWaiting;
  if (blinking) h = mix(h, now / 400);
  if (!force && h == lastHash_ && now - lastDraw_ < 2000) return;
  lastHash_ = h;
  lastDraw_ = now;

  canvas.fillScreen(AppSettings::rgb565(s.colBg));
  switch (r.mode()) {
    case Mode::Master: drawLevel(r, s, false, now); break;
    case Mode::Sub: drawLevel(r, s, true, now); break;
    case Mode::Memory: drawMemory(r, s, now); break;
    case Mode::Media: drawMedia(r, s, ex, now); break;
  }

  // Dynamic mode dots at top: only enabled modes, in configured modeOrder
  const uint32_t allCols[4] = {s.colMaster, s.colSub, s.colMem, s.colMedia};
  Mode vis[4];
  uint16_t visCols[4];
  int visCount = 0;
  for (int i = 0; i < 4; ++i) {
    Mode m = r.modeAtOrder(i);
    if (r.modeEnabled(m)) {
      vis[visCount] = m;
      visCols[visCount] = AppSettings::rgb565(allCols[(uint8_t)m]);
      ++visCount;
    }
  }
  uint16_t track = AppSettings::rgb565(s.colTrack);
  if (visCount > 1) {
    int spacing = 16;
    int x0 = CX - ((visCount - 1) * spacing) / 2;
    for (int i = 0; i < visCount; ++i) {
      int x = x0 + i * spacing;
      if (r.mode() == vis[i]) canvas.fillCircle(x, 24, 5, visCols[i]);
      else canvas.drawCircle(x, 24, 4, track);
    }
  }

  if (r.mode() != Mode::Media) drawStatus(r, s, now, batteryPct);
  canvas.pushSprite(0, 0);
}
