#include "sixten_remote.h"

#include <stdio.h>
#include <string.h>

namespace sixten {

const char* modeName(Mode m) {
  switch (m) {
    case Mode::Master: return "MASTER";
    case Mode::Sub: return "SUB";
    case Mode::Memory: return "MEMORY";
    case Mode::Media: return "MEDIA";
  }
  return "?";
}

const char* connName(Conn c) {
  switch (c) {
    case Conn::Offline: return "Offline";
    case Conn::Connecting: return "Connecting...";
    case Conn::Reading: return "Reading...";
    case Conn::Connected: return "Connected";
    case Conn::NotFound: return "DSP not found";
    case Conn::Error: return "Error";
    case Conn::Unsupported: return "Unsupported device";
  }
  return "?";
}

static inline int32_t clamp32(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : (v > hi ? hi : v); }
static inline bool elapsed(uint32_t now, uint32_t since, uint32_t ms) { return (uint32_t)(now - since) >= ms; }

Remote::Remote(const RemoteConfig& cfg) : cfg_(cfg) {
  memset(&names_, 0, sizeof names_);
  mode_ = homeMode();
}

void Remote::setConfig(const RemoteConfig& c) {
  uint16_t oldMask = subChMask();
  cfg_ = c;
  if (!modeEnabled(mode_)) setMode(homeMode());
  if (subChMask() != oldMask && sub_.known) {
    uint8_t p = subPrimaryCh();
    sub_.dev = devCh_[p];
    sub_.target = sub_.dev;
    sub_.hold = false;
    sub_.burst = false;
    for (uint8_t i = 0; i < MAX_OUTPUTS; ++i)
      subOffsets_[i] = (int16_t)(devCh_[i] - devCh_[p]);
    if (link_ && link_->ready()) pendingReads_ |= R_GAINS;
  }
  if (cfg_.voltageEnabled && !voltageKnown_ && link_ && link_->ready()) {
    pendingReads_ |= R_VOLTAGE;
  }
}

uint8_t Remote::enabledModesMask() const {
  uint8_t m = cfg_.enabledModes & 0x0Fu;
  return m ? m : MODE_MASTER;
}

bool Remote::modeEnabled(Mode m) const {
  return (enabledModesMask() & (1u << (uint8_t)m)) != 0;
}

static bool validOrder(const uint8_t o[4]) {
  uint8_t seen = 0;
  for (int i = 0; i < 4; ++i) {
    if (o[i] > 3) return false;
    seen |= (uint8_t)(1u << o[i]);
  }
  return seen == 0x0Fu;
}

Mode Remote::modeAtOrder(int idx) const {
  if (idx < 0 || idx >= 4) return Mode::Master;
  if (validOrder(cfg_.modeOrder)) return (Mode)cfg_.modeOrder[idx];
  return (Mode)idx;
}

Mode Remote::homeMode() const {
  for (int i = 0; i < 4; ++i) {
    Mode m = modeAtOrder(i);
    if (modeEnabled(m)) return m;
  }
  return Mode::Master;
}

uint8_t Remote::enabledModeCount() const {
  uint8_t m = enabledModesMask();
  uint8_t n = 0;
  for (int i = 0; i < 4; ++i)
    if (m & (1u << i)) ++n;
  return n;
}

Mode Remote::nextEnabledMode(Mode cur) const {
  int pos = 0;
  for (int i = 0; i < 4; ++i) {
    if (modeAtOrder(i) == cur) { pos = i; break; }
  }
  for (int step = 1; step <= 4; ++step) {
    Mode cand = modeAtOrder((pos + step) & 3);
    if (modeEnabled(cand)) return cand;
  }
  return homeMode();
}

bool Remote::needsDsp() const {
  uint8_t m = enabledModesMask();
  return (m & (MODE_MASTER | MODE_SUB | MODE_MEMORY)) != 0 || cfg_.voltageEnabled;
}

uint16_t Remote::subChMask() const {
  uint16_t m = cfg_.subChMask & ((1u << MAX_OUTPUTS) - 1u);
  return m ? m : ((1u << 8) | (1u << 9));
}

uint8_t Remote::gainReadCount() const {
  // Read 12 channels on a Six Twelve (ProId 0xF137) or whenever CH11/CH12 is selected;
  // otherwise keep 10 channels for SixTen (0xF135).
  if (link_ && link_->info().proid == PROID_SIX12) return MAX_OUTPUTS;
  return (subChMask() & 0x0C00u) ? MAX_OUTPUTS : NUM_OUTPUTS;
}

uint8_t Remote::subPrimaryCh() const {
  uint16_t m = subChMask();
  for (uint8_t i = 0; i < MAX_OUTPUTS; ++i)
    if (m & (1u << i)) return i;
  return 8;
}

uint8_t Remote::subChannelCount() const {
  uint16_t m = subChMask();
  uint8_t n = 0;
  for (uint8_t i = 0; i < MAX_OUTPUTS; ++i)
    if (m & (1u << i)) ++n;
  return n;
}

int16_t Remote::subOffset() const {
  uint16_t m = subChMask();
  uint8_t p = subPrimaryCh();
  for (uint8_t i = p + 1; i < MAX_OUTPUTS; ++i)
    if (m & (1u << i)) return subOffsets_[i];
  return 0;
}

// ---- inputs -------------------------------------------------------------------------------

void Remote::input(uint32_t now) {
  now_ = now;
  lastInput_ = now;
  armed_ = true;
}

void Remote::activity(uint32_t now) { input(now); }

void Remote::wake(uint32_t now) {
  input(now);
  setMode(homeMode());
  readsDone_ = false;
  if (link_ && needsDsp()) {
    link_->reset();  // also forgets an earlier "unsupported" so the user can retry
    link_->open();
  }
}

void Remote::prepareSleep() {
  if (link_) link_->close();
}

int16_t Remote::upper(const Level& lv, int16_t cap) const {
  if (!lv.known) return GAIN_MAX_CDB - GAIN_MIN_CDB;  // relative change; clamped on read
  return lv.dev > cap ? lv.dev : cap;                 // never force a value already above the cap down
}

void Remote::knobLevel(Level& lv, int16_t cap, int steps, uint32_t now) {
  if (!lv.burst || elapsed(now, lv.lastKnobAt, cfg_.burstGapMs)) {
    lv.burst = true;
    lv.burstBase = lv.target;
  }
  lv.lastKnobAt = now;
  int32_t cur = lv.hold ? lv.held : lv.target;
  int32_t want = cur + (int32_t)steps * cfg_.stepCdb;
  int32_t hi = upper(lv, cap);
  int32_t lo = lv.known ? cfg_.minCdb : -(GAIN_MAX_CDB - GAIN_MIN_CDB);
  int32_t v = clamp32(want, lo, hi);
  if (want > hi && steps > 0) {
    char m[32];
    snprintf(m, sizeof m, "Max %+d dB", cap / 100);
    setMessage(m, false, 1500);
  }
  if (cfg_.jumpConfirmCdb > 0 && v > (int32_t)lv.burstBase + cfg_.jumpConfirmCdb) {
    lv.hold = true;
    lv.held = (int16_t)v;
    lv.target = (int16_t)(lv.burstBase + cfg_.jumpConfirmCdb);
  } else {
    lv.hold = false;
    lv.target = (int16_t)v;
  }
}

void Remote::confirmHold(Level& lv) {
  lv.target = lv.held;
  lv.hold = false;
  lv.burst = false;
  setMessage("Confirmed", false, 1200);
}

void Remote::knob(int steps, uint32_t now) {
  if (!steps) return;
  input(now);
  switch (mode_) {
    case Mode::Master:
      knobLevel(master_, cfg_.masterMaxCdb, steps, now);
      break;
    case Mode::Sub:
      knobLevel(sub_, cfg_.subMaxCdb, steps, now);
      break;
    case Mode::Memory:
      if (memoryLoading()) break;
      memConfirm_ = false;
      memSel_ = (int)clamp32(memSel_ + steps, 0, NUM_MEMORIES - 1);
      memChosen_ = memSel_ != memoryCurrent();
      break;
    case Mode::Media:
      mediaSteps_ += steps;
      break;
  }
}

void Remote::setMode(Mode m) {
  if (!modeEnabled(m)) m = homeMode();
  if (m != mode_) {
    master_.hold = sub_.hold = false;
    master_.burst = sub_.burst = false;
  }
  memConfirm_ = false;
  memChosen_ = false;
  if (m == Mode::Memory && memoryCurrent() >= 0) memSel_ = memoryCurrent();
  mode_ = m;
}

void Remote::taps(int count, uint32_t now) {
  input(now);
  if (count <= 0) return;
  if (cfg_.tapCycles) count = 1;  // every tap is "next" (taps resolve instantly)
  if (count == 1) {
    if (mode_ == Mode::Master && master_.hold) return confirmHold(master_);
    if (mode_ == Mode::Sub && sub_.hold) return confirmHold(sub_);
    if (mode_ == Mode::Memory) {
      if (memoryLoading()) {
        setMessage("Loading...", false, 1500);
        return;
      }
      if (memConfirm_) {
        memConfirm_ = false;
        loadSlot_ = (uint8_t)(FIRST_MEMORY_SLOT + memSel_);
        loadPending_ = true;
        return;
      }
      // Cycling scheme: a tap only asks to load once the knob has picked another memory;
      // otherwise it moves on to the next enabled mode. Original scheme: a tap always asks.
      if (!cfg_.tapCycles || memChosen_) {
        memConfirm_ = true;
        memConfirmAt_ = now;
        return;
      }
    }
    if (mode_ == Mode::Media && enabledModeCount() == 1) {
      ++mediaPlayPause_;
      setMessage("Play / Pause", false, 1200);
      return;
    }
    if (!cfg_.tapCycles) {
      setMode(homeMode());
      return;
    }
    setMode(nextEnabledMode(mode_));
    return;
  }
  // Multi-tap: 1..4 selects the Nth enabled mode in modeOrder
  int seen = 0;
  for (int i = 0; i < 4; ++i) {
    Mode m = modeAtOrder(i);
    if (modeEnabled(m)) {
      if (++seen == count) { setMode(m); return; }
    }
  }
}

void Remote::longPress(uint32_t now) {
  input(now);
  if (mode_ == Mode::Media) {
    switch (cfg_.mediaLongAction) {
      case MediaLongAction::PlayPause:
        ++mediaPlayPause_;
        setMessage("Play / Pause", false, 1200);
        return;
      case MediaLongAction::MediaMute:
        ++mediaMute_;
        setMessage("Media Mute", false, 1200);
        return;
      case MediaLongAction::DspMute:
        break;  // fall through to DSP master mute
    }
  }
  if (!needsDsp()) {
    ++mediaMute_;
    setMessage("Media Mute", false, 1200);
    return;
  }
  targetMute_ = !targetMute_;
  setMessage(targetMute_ ? "MUTE ALL" : "Unmuted", false, 1500);
}

int Remote::takeMediaSteps() {
  int s = mediaSteps_;
  mediaSteps_ = 0;
  return s;
}

bool Remote::takeMediaPlayPause() {
  if (!mediaPlayPause_) return false;
  --mediaPlayPause_;
  return true;
}

bool Remote::takeMediaMute() {
  if (!mediaMute_) return false;
  --mediaMute_;
  return true;
}

// ---- state --------------------------------------------------------------------------------

int16_t Remote::subTargetFor(uint8_t ch) const {
  if (ch == subPrimaryCh()) return sub_.target;
  return (int16_t)clamp32((int32_t)sub_.target + subOffsets_[ch], GAIN_MIN_CDB, GAIN_MAX_CDB);
}

bool Remote::masterUnsent() const {
  return master_.known && (master_.target != master_.dev || targetMute_ != devMute_);
}

bool Remote::subUnsent() const {
  if (!sub_.known) return false;
  uint16_t m = subChMask();
  for (uint8_t i = 0; i < MAX_OUTPUTS; ++i) {
    if ((m & (1u << i)) && subTargetFor(i) != devCh_[i]) return true;
  }
  return false;
}

bool Remote::hasUnsentWork() const {
  if (loadPending_ || loadInFlight_) return true;
  if (master_.verify || sub_.verify || verifyLoadSlot_) return true;  // not yet read back
  if (master_.target != master_.dev || targetMute_ != devMute_) return true;  // known or not
  if (sub_.known ? subUnsent() : sub_.target != sub_.dev) return true;
  return false;
}

int Remote::memoryCurrent() const {
  if (!pinfoKnown_) return -1;
  int c = (int)pinfo_.current - FIRST_MEMORY_SLOT;
  return (c >= 0 && c < NUM_MEMORIES) ? c : -1;
}

const char* Remote::memoryName(int i) const {
  if (!namesKnown_ || i < 0 || i >= NUM_MEMORIES) return "";
  int slot = FIRST_MEMORY_SLOT + i;
  if (!names_.present[slot] || !names_.names[slot][0]) return "";
  char num[4];
  snprintf(num, sizeof num, "%d", i + 1);
  if (strcmp(num, names_.names[slot]) == 0) return "";  // the app names memories "1".."6"
  return names_.names[slot];
}

void Remote::rebase(Level& lv, int16_t read, int16_t cap) {
  // Relative (keep the user's unsent change on top of the fresh value) unless an earlier
  // set's outcome is unknown, in which case the target is kept as an absolute value.
  int32_t shift = lv.unconfirmed ? 0 : (int32_t)read - lv.dev;
  lv.unconfirmed = false;
  lv.dev = read;
  lv.known = true;
  int32_t hi = upper(lv, cap);
  lv.target = (int16_t)clamp32(lv.target + shift, cfg_.minCdb, hi);
  lv.burstBase = (int16_t)clamp32(lv.burstBase + shift, cfg_.minCdb, hi);
  if (lv.hold) {
    lv.held = (int16_t)clamp32(lv.held + shift, cfg_.minCdb, hi);
    if (lv.held <= lv.target) lv.hold = false;
  }
}

void Remote::setMessage(const char* m, bool error, uint32_t durMs) {
  snprintf(msg_, sizeof msg_, "%s", m);
  msgError_ = error;
  msgUntil_ = now_ + durMs;
}

const char* Remote::message(uint32_t now) const {
  if (!msg_[0] || (int32_t)(now - msgUntil_) >= 0) return nullptr;
  return msg_;
}

Conn Remote::conn() const {
  if (!link_) return Conn::Offline;
  switch (link_->state()) {
    case LinkState::Connecting:
    case LinkState::Backoff:
    case LinkState::Handshake:
      return Conn::Connecting;
    case LinkState::Ready:
      return readsDone_ ? Conn::Connected : Conn::Reading;
    case LinkState::Failed:
      return link_->lastConnectFail() == ConnectFail::NotFound ? Conn::NotFound : Conn::Error;
    case LinkState::Unsupported:
      return Conn::Unsupported;
    case LinkState::Disconnected:
      return err_[0] ? Conn::Error : Conn::Offline;
  }
  return Conn::Offline;
}

const char* Remote::connDetail() const {
  if (!link_) return "";
  Conn c = conn();
  if (c == Conn::Error && err_[0]) return err_;
  if (c == Conn::Connecting || c == Conn::Unsupported || c == Conn::Error) return link_->detail();
  return "";
}

bool Remote::wantSleep(uint32_t now) const {
  if (!cfg_.sleepIdleMs) return false;  // "never sleep" (car power): only the screen turns off
  uint32_t idle = now - lastInput_;
  if (idle < cfg_.sleepIdleMs) return false;
  if (idle >= cfg_.sleepHardMs) return true;
  if (link_ && link_->busy()) return false;
  bool stuck = !armed_ || (link_ && link_->state() == LinkState::Unsupported);
  if (hasUnsentWork() && !stuck) return false;
  return true;
}

// ---- link events --------------------------------------------------------------------------

void Remote::onLinkState(LinkState s, const char* detail) {
  if (s == LinkState::Failed) {
    armed_ = false;  // stop retrying until the user does something
    snprintf(err_, sizeof err_, "%s", detail);
  }
  if (s == LinkState::Unsupported) armed_ = false;
}

void Remote::onLinkReady(const DeviceInfo&) {
  pendingReads_ = R_MASTER | R_GAINS | R_PINFO | R_PNAMES;
  if (cfg_.voltageEnabled) pendingReads_ |= R_VOLTAGE;
  readsDone_ = false;
  err_[0] = 0;
}

void Remote::onCompletion(const Completion& c) {
  const bool ok = c.result == ReqResult::Ok;
  bool bad = false;  // a reply arrived but could not be decoded
  if (c.result == ReqResult::Failed) {
    armed_ = false;
    snprintf(err_, sizeof err_, "%s", c.detail);
  }
  switch (c.tag) {
    case T_READ_MASTER: {
      if (!ok) {
        if (c.result == ReqResult::Failed && master_.unconfirmed && master_.known) master_.verify = true;
        break;
      }
      pendingReads_ &= ~R_MASTER;
      ChannelGain m;
      if (!decMaster(c.reply, c.replyLen, m)) {
        snprintf(err_, sizeof err_, "bad master reply");
        bad = true;
        break;
      }
      bool flip = targetMute_ != devMute_;  // a mute toggle not yet sent
      bool absolute = master_.unconfirmed;
      rebase(master_, m.gainCdb, cfg_.masterMaxCdb);
      devMute_ = m.mute;
      if (!absolute) targetMute_ = m.mute != flip;
      devPhase_ = m.phase;
      break;
    }
    case T_READ_GAINS: {
      if (!ok) {
        if (c.result == ReqResult::Failed && sub_.unconfirmed && sub_.known) sub_.verify = true;
        break;
      }
      pendingReads_ &= ~R_GAINS;
      ChannelGain g[MAX_OUTPUTS];
      size_t n = 0;
      uint16_t mask = subChMask();
      uint8_t hiCh = 0;
      for (uint8_t i = 0; i < MAX_OUTPUTS; ++i)
        if (mask & (1u << i)) hiCh = i;
      if (!decGains(c.reply, c.replyLen, g, MAX_OUTPUTS, n) || n <= hiCh) {
        snprintf(err_, sizeof err_, "bad gain reply");
        bad = true;
        break;
      }
      for (size_t i = 0; i < n && i < MAX_OUTPUTS; ++i) ch_[i] = g[i];
      // Adopt channel offsets from the device only when no sub change of ours is in
      // progress; otherwise a read between two channel sets would see a half-applied
      // pair and freeze that difference in.
      bool settled = !sub_.known || (!sub_.unconfirmed && !subUnsent());
      uint8_t p = subPrimaryCh();
      rebase(sub_, ch_[p].gainCdb, cfg_.subMaxCdb);
      for (size_t i = 0; i < n && i < MAX_OUTPUTS; ++i) devCh_[i] = ch_[i].gainCdb;
      if (settled) {
        for (size_t i = 0; i < n && i < MAX_OUTPUTS; ++i)
          subOffsets_[i] = (int16_t)(ch_[i].gainCdb - ch_[p].gainCdb);
      }
      break;
    }
    case T_READ_PINFO:
      if (!ok) break;
      pendingReads_ &= ~R_PINFO;
      pinfoKnown_ = decPresetInfo(c.reply, c.replyLen, pinfo_);
      if (verifyLoadSlot_ && pinfoKnown_ && pinfo_.current != verifyLoadSlot_) {
        char m[40];
        snprintf(m, sizeof m, "Memory %d NOT loaded", verifyLoadSlot_ - FIRST_MEMORY_SLOT + 1);
        setMessage(m, true, 5000);
      }
      verifyLoadSlot_ = 0;
      break;
    case T_READ_PNAMES:
      if (!ok) break;
      pendingReads_ &= ~R_PNAMES;
      namesKnown_ = decPresetNames(c.reply, c.replyLen, names_);
      break;
    case T_READ_VOLTAGE:
    case T_PING:
      if (ok) {
        pendingReads_ &= ~R_VOLTAGE;
        uint16_t cv = 0;
        if (decVoltage(c.reply, c.replyLen, cv)) {
          voltageCv_ = cv;
          voltageKnown_ = true;
          lastVoltageAt_ = now_;
        }
      }
      break;
    case T_SET_MASTER:
      if (ok || c.result == ReqResult::Rejected) master_.unconfirmed = false;
      if (ok) {
        master_.dev = inflightGain_;
        devMute_ = inflightMute_;
        master_.verify = true;
      } else if (c.result == ReqResult::Rejected) {
        master_.target = master_.dev;
        master_.hold = false;
        targetMute_ = devMute_;
        setMessage("DSP refused master", true, 4000);
      }
      break;
    case T_SET_SUB: {
      if (ok || c.result == ReqResult::Rejected) sub_.unconfirmed = false;
      if (ok) {
        devCh_[inflightCh_] = inflightGain_;
        if (inflightCh_ == subPrimaryCh()) sub_.dev = inflightGain_;
        sub_.verify = true;
      } else if (c.result == ReqResult::Rejected) {
        uint8_t p = subPrimaryCh();
        sub_.target = sub_.dev;
        sub_.hold = false;
        for (uint8_t i = 0; i < MAX_OUTPUTS; ++i)
          subOffsets_[i] = (int16_t)(devCh_[i] - devCh_[p]);
        char m[32];
        snprintf(m, sizeof m, "DSP refused CH%u", (unsigned)(inflightCh_ + 1));
        setMessage(m, true, 4000);
      }
      break;
    }
    case T_LOAD: {
      loadInFlight_ = false;
      char m[40];
      int k = loadSlot_ - FIRST_MEMORY_SLOT + 1;
      if (ok) {
        pinfo_.current = loadSlot_;
        verifyLoadSlot_ = loadSlot_;
        pendingReads_ |= R_MASTER | R_GAINS | R_PINFO;  // everything live just changed
        snprintf(m, sizeof m, "Memory %d loaded", k);
        setMessage(m, false, 2500);
        setMode(homeMode());
      } else if (c.result == ReqResult::Rejected) {
        snprintf(m, sizeof m, "DSP refused Memory %d", k);
        setMessage(m, true, 4000);
      } else if (c.result != ReqResult::Unsupported) {
        // an action, not a state: never retried behind the user's back, but always shown
        snprintf(m, sizeof m, "Memory %d NOT loaded", k);
        setMessage(m, true, 5000);
      }
      break;
    }
    default:
      break;
  }
  if (ok) {
    if (!(pendingReads_ & (R_MASTER | R_GAINS))) readsDone_ = true;
    if (!bad) err_[0] = 0;
  }
}

// ---- scheduler ----------------------------------------------------------------------------

void Remote::schedule() {
  if (!link_ || link_->busy() || !armed_) return;
  if (!needsDsp()) return;
  LinkState s = link_->state();
  if (s == LinkState::Unsupported) return;
  if (!link_->ready()) {
    const bool stay = cfg_.disconnectIdleMs == 0;
    bool userActive = stay || !elapsed(now_, lastInput_, cfg_.disconnectIdleMs);
    if ((userActive || hasUnsentWork()) && (s == LinkState::Disconnected || s == LinkState::Failed))
      link_->open();
    return;
  }
  uint8_t p[8];
  if (pendingReads_) {
    if (pendingReads_ & R_MASTER) link_->submit(Cmd::MASTERVOL_GET, nullptr, 0, T_READ_MASTER);
    else if (pendingReads_ & R_GAINS)
      link_->submit(Cmd::GAIN_MULTI_GET, p, encGainMultiGet(gainReadCount(), p), T_READ_GAINS);
    else if (pendingReads_ & R_PINFO) link_->submit(Cmd::PRESET_INFO_GET, nullptr, 0, T_READ_PINFO);
    else if (pendingReads_ & R_PNAMES) link_->submit(Cmd::PRESET_NAME_MULTI_GET, nullptr, 0, T_READ_PNAMES);
    else link_->submit(Cmd::VOLTAGE_GET, nullptr, 0, T_READ_VOLTAGE);
    return;
  }
  if (masterUnsent()) {
    inflightGain_ = master_.target;
    inflightMute_ = targetMute_;
    master_.unconfirmed = true;
    link_->submit(Cmd::MASTERVOL_SET, p, encMasterSet(inflightGain_, inflightMute_, devPhase_, p),
                  T_SET_MASTER);
    return;
  }
  if (subUnsent()) {
    sub_.unconfirmed = true;
    uint16_t mask = subChMask();
    uint8_t prim = subPrimaryCh();
    uint8_t ch = prim;
    if (sub_.target == sub_.dev) {
      for (uint8_t i = 0; i < MAX_OUTPUTS; ++i) {
        if ((mask & (1u << i)) && subTargetFor(i) != devCh_[i]) {
          ch = i;
          break;
        }
      }
    }
    inflightCh_ = ch;
    inflightGain_ = subTargetFor(ch);
    link_->submit(Cmd::GAIN_SET, p, encGainSet(ch, inflightGain_, ch_[ch].mute, ch_[ch].phase, p),
                  T_SET_SUB);
    return;
  }
  // read-back verification once the knob has rested (absolute: a mismatch is resent)
  if (master_.verify && elapsed(now_, master_.lastKnobAt, cfg_.verifyDelayMs)) {
    master_.verify = false;
    master_.unconfirmed = true;
    link_->submit(Cmd::MASTERVOL_GET, nullptr, 0, T_READ_MASTER);
    return;
  }
  if (sub_.verify && elapsed(now_, sub_.lastKnobAt, cfg_.verifyDelayMs)) {
    sub_.verify = false;
    sub_.unconfirmed = true;
    link_->submit(Cmd::GAIN_MULTI_GET, p, encGainMultiGet(gainReadCount(), p), T_READ_GAINS);
    return;
  }
  if (loadPending_) {
    loadPending_ = false;
    loadInFlight_ = true;
    link_->submit(Cmd::PRESET_LOAD, p, encPresetLoad(loadSlot_, p), T_LOAD);
    return;
  }
  // periodic voltage read when voltage display is enabled (also doubles as keepalive!)
  if (cfg_.voltageEnabled && cfg_.voltagePollMs && elapsed(now_, lastVoltageAt_, cfg_.voltagePollMs)) {
    lastVoltageAt_ = now_;
    lastPing_ = now_;
    link_->submit(Cmd::VOLTAGE_GET, nullptr, 0, T_READ_VOLTAGE);
    return;
  }
  // staying connected: a cheap read now and then, so a dead link is noticed (and rebuilt)
  // while the Dial sits idle rather than at the next knob turn
  if (cfg_.disconnectIdleMs == 0 && cfg_.keepaliveMs && elapsed(now_, lastPing_, cfg_.keepaliveMs)) {
    lastPing_ = now_;
    link_->submit(Cmd::VOLTAGE_GET, nullptr, 0, T_PING);
  }
}

void Remote::tick(uint32_t now) {
  now_ = now;
  Level* lvs[2] = {&master_, &sub_};
  for (Level* lv : lvs) {
    if (lv->hold && elapsed(now, lv->lastKnobAt, cfg_.jumpConfirmTimeoutMs)) {
      lv->hold = false;
      setMessage("Jump cancelled", false, 2000);
    }
  }
  if (memConfirm_ && elapsed(now, memConfirmAt_, cfg_.memoryConfirmMs)) memConfirm_ = false;
  if (cfg_.memoryIdleReturnMs && mode_ != homeMode() && !memoryLoading() && !master_.hold &&
      !sub_.hold && elapsed(now, lastInput_, cfg_.memoryIdleReturnMs))
    setMode(homeMode());
  // connect when used: drop the link once idle, but never with a user change unsent
  if (cfg_.disconnectIdleMs && link_ && link_->active() && elapsed(now, lastInput_, cfg_.disconnectIdleMs) &&
      !link_->busy() && !hasUnsentWork())
    link_->close();
  schedule();
}

// ---- gestures -----------------------------------------------------------------------------

void Gestures::press(uint32_t now) {
  if (down_) return;
  down_ = true;
  longFired_ = false;
  downAt_ = now;
}

void Gestures::release(uint32_t now) {
  if (!down_) return;
  down_ = false;
  if (longFired_) {
    count_ = 0;
    return;
  }
  ++count_;
  upAt_ = now;
}

Gestures::Event Gestures::poll(uint32_t now, int& taps) {
  if (down_ && !longFired_ && (uint32_t)(now - downAt_) >= longPressMs) {
    longFired_ = true;
    count_ = 0;
    return LongPress;
  }
  if (!down_ && count_ > 0 && (count_ >= maxTaps || (uint32_t)(now - upAt_) >= tapGapMs)) {
    taps = count_;
    count_ = 0;
    return Taps;
  }
  return None;
}

}  // namespace sixten
