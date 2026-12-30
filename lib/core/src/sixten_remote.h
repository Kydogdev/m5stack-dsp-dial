// The remote's brain: modes, knob coalescing (newest value wins), safety rules, reads on
// connect, "connect when used" idle policy. Plain C++; drives a sixten::Link.
//
// Model per level (master gain, sub gain):
//   dev    = what the DSP last confirmed (read or ACKed)
//   target = what the user wants
// A set is sent only while target != dev, only when the link is idle (one in flight), and
// always carries the newest target, so a fast knob spin collapses into a few frames.
// A read rebases target by (read - dev), so a knob change made before the first read, or
// while disconnected, is kept as a relative change and applied to the fresh value.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "sixten_link.h"
#include "sixten_protocol.h"

namespace sixten {

enum class Mode : uint8_t { Master, Sub, Memory, Media };
const char* modeName(Mode m);

constexpr uint8_t MODE_MASTER = 1u << 0;
constexpr uint8_t MODE_SUB = 1u << 1;
constexpr uint8_t MODE_MEMORY = 1u << 2;
constexpr uint8_t MODE_MEDIA = 1u << 3;

enum class MediaLongAction : uint8_t { PlayPause = 0, MediaMute = 1, DspMute = 2 };

enum class Conn : uint8_t { Offline, Connecting, Reading, Connected, NotFound, Error, Unsupported };
const char* connName(Conn c);

struct RemoteConfig {
  int16_t masterMaxCdb = 0;      // safety cap for master (default 0 dB)
  int16_t subMaxCdb = 600;       // cap for the sub channels (protocol max +6 dB)
  int16_t minCdb = GAIN_MIN_CDB;
  int16_t stepCdb = 100;         // 1 dB per detent (50 = 0.5, 100 = 1.0, 200 = 2.0)
  int16_t jumpConfirmCdb = 600;  // a rise of more than this in one burst needs a press (0 = off)
  uint32_t burstGapMs = 1500;    // knob pause that ends a burst
  uint32_t jumpConfirmTimeoutMs = 5000;
  uint32_t memoryConfirmMs = 4000;
  uint32_t memoryIdleReturnMs = 12000;  // non-home modes fall back to homeMode after this idle time (0 = never)
  // true: one tap steps through enabled modes (instant, no multi-tap wait).
  // false: multi-tap scheme, 1 tap = master, 2 = sub, 3 = memory, 4 = media.
  bool tapCycles = false;  // the Dial enables it from settings (TAP_CYCLES)
  uint32_t disconnectIdleMs = 30000;  // 0 = stay connected (reconnects by itself after a drop)
  uint32_t keepaliveMs = 15000;       // while staying connected and idle, check the link this often
  uint32_t sleepIdleMs = 60000;       // 0 = never sleep
  uint32_t sleepHardMs = 120000;  // sleep even if an unsent change is still being retried
  uint32_t verifyDelayMs = 400;   // read-back this long after the knob stops
  uint16_t subChMask = (1u << 8) | (1u << 9);  // bitmask of CH1..CH12 (bits 0..11); default CH9+CH10
  uint8_t enabledModes = MODE_MASTER | MODE_SUB | MODE_MEMORY;
  uint8_t modeOrder[4] = {0, 1, 2, 3};  // click-through order of Mode values (0..3)
  MediaLongAction mediaLongAction = MediaLongAction::PlayPause;
  bool voltageEnabled = false;
  uint32_t voltagePollMs = 5000;  // poll VOLTAGE_GET this often when voltageEnabled
};

struct Level {
  bool known = false;
  int16_t dev = 0;
  int16_t target = 0;
  // burst / jump confirm
  bool burst = false;
  uint32_t lastKnobAt = 0;
  int16_t burstBase = 0;
  bool hold = false;  // a rise beyond jumpConfirm is waiting for a press
  int16_t held = 0;
  // A set was sent but never confirmed (no ACK): the DSP may or may not have applied it,
  // so the next read must not rebase the target relatively (that could apply it twice).
  bool unconfirmed = false;
  // ACKs carry no command id, so a stray late ACK can "confirm" a set that was lost on
  // air. As in sixten-tool (Dsp.flush verify=True) every ACKed change is read back once
  // the knob rests; a mismatch is simply sent again.
  bool verify = false;
};

class Remote : public LinkListener {
 public:
  // The Link needs the Remote as its listener, so construct the Remote first and then
  // attach the Link with setLink() before the first tick.
  explicit Remote(const RemoteConfig& cfg = RemoteConfig());
  void setLink(Link* l) { link_ = l; }
  void setConfig(const RemoteConfig& c);

  // ---- inputs ----
  void wake(uint32_t now);            // boot / wake from sleep: connect and read
  void knob(int steps, uint32_t now);  // detents, + = clockwise
  void taps(int count, uint32_t now);  // resolved 1..4 taps
  void longPress(uint32_t now);        // mute all / unmute (or media action in Media mode)
  void activity(uint32_t now);         // any other interaction (re-arms retries)
  void tick(uint32_t now);
  void prepareSleep();                 // closes the link

  // ---- outputs ----
  bool wantSleep(uint32_t now) const;
  Mode mode() const { return mode_; }
  Mode homeMode() const;
  Mode modeAtOrder(int idx) const;
  bool modeEnabled(Mode m) const;
  uint8_t enabledModesMask() const;
  bool needsDsp() const;
  Conn conn() const;
  const char* connDetail() const;
  const Level& master() const { return master_; }
  bool masterMuted() const { return targetMute_; }
  bool masterUnsent() const;
  const Level& sub() const { return sub_; }
  int16_t subOffset() const;  // offset of 2nd selected sub channel relative to primary (0 if 1 ch)
  uint16_t subChMask() const;
  uint8_t subPrimaryCh() const;
  uint8_t subChannelCount() const;
  bool subUnsent() const;
  int memorySel() const { return memSel_; }         // 0..5 = Memory 1..6
  int memoryCurrent() const;                         // 0..5, or -1 if unknown / not a memory
  bool memoryConfirming() const { return memConfirm_; }
  bool memoryLoading() const { return loadPending_ || loadInFlight_; }
  const char* memoryName(int i) const;               // "" if none worth showing
  bool namesKnown() const { return namesKnown_; }
  bool voltageKnown() const { return voltageKnown_; }
  uint16_t voltageCentiV() const { return voltageCv_; }
  // Media mode events (drained by firmware BLE HID handler)
  int takeMediaSteps();
  bool takeMediaPlayPause();
  bool takeMediaMute();
  const char* message(uint32_t now) const;           // transient message, or nullptr
  bool messageIsError() const { return msgError_; }
  bool hasUnsentWork() const;
  uint32_t lastInput() const { return lastInput_; }
  const RemoteConfig& config() const { return cfg_; }

  // LinkListener
  void onLinkState(LinkState s, const char* detail) override;
  void onLinkReady(const DeviceInfo& info) override;
  void onCompletion(const Completion& c) override;

 private:
  enum Tag : uint32_t {
    T_READ_MASTER = 1, T_READ_GAINS, T_READ_PINFO, T_READ_PNAMES, T_READ_VOLTAGE,
    T_SET_MASTER, T_SET_SUB, T_LOAD, T_PING
  };
  enum : uint8_t { R_MASTER = 1, R_GAINS = 2, R_PINFO = 4, R_PNAMES = 8, R_VOLTAGE = 16 };

  void input(uint32_t now);
  void knobLevel(Level& lv, int16_t cap, int steps, uint32_t now);
  void confirmHold(Level& lv);
  void rebase(Level& lv, int16_t read, int16_t cap);
  int16_t upper(const Level& lv, int16_t cap) const;
  int16_t subTargetFor(uint8_t ch) const;
  uint8_t gainReadCount() const;
  Mode nextEnabledMode(Mode cur) const;
  uint8_t enabledModeCount() const;
  void schedule();
  void setMessage(const char* m, bool error, uint32_t durMs = 3000);
  void setMode(Mode m);

  Link* link_ = nullptr;
  RemoteConfig cfg_;
  uint32_t now_ = 0;
  uint32_t lastInput_ = 0;
  bool armed_ = true;  // false after a final failure until the user does something
  Mode mode_ = Mode::Master;

  Level master_;
  bool devMute_ = false, targetMute_ = false, devPhase_ = false;
  Level sub_;  // primary selected sub channel drives the displayed value
  int16_t devCh_[MAX_OUTPUTS] = {};
  int16_t subOffsets_[MAX_OUTPUTS] = {};
  ChannelGain ch_[MAX_OUTPUTS];  // mute / phase as read, preserved on every set

  uint8_t pendingReads_ = 0;
  bool readsDone_ = false;  // first full read since this connection finished

  int memSel_ = 0;
  bool memChosen_ = false;
  uint32_t lastPing_ = 0;
  uint32_t lastVoltageAt_ = 0;
  bool voltageKnown_ = false;
  uint16_t voltageCv_ = 0;
  bool memConfirm_ = false;
  uint32_t memConfirmAt_ = 0;
  bool loadPending_ = false, loadInFlight_ = false;
  uint8_t loadSlot_ = 0;
  uint8_t verifyLoadSlot_ = 0;  // PRESET_INFO after a load must report this slot
  PresetInfo pinfo_;
  bool pinfoKnown_ = false;
  PresetNames names_;
  bool namesKnown_ = false;

  // media mode queued events
  int mediaSteps_ = 0;
  uint8_t mediaPlayPause_ = 0;
  uint8_t mediaMute_ = 0;

  // what is in flight (applied to dev on ACK)
  int16_t inflightGain_ = 0;
  bool inflightMute_ = false;
  uint8_t inflightCh_ = 0;

  char msg_[48] = "";
  bool msgError_ = false;
  uint32_t msgUntil_ = 0;
  char err_[64] = "";  // sticky error until the next success
};

// Button / touch gesture detector: taps (1..maxTaps) and long press.
class Gestures {
 public:
  enum Event : uint8_t { None, Taps, LongPress };
  uint32_t longPressMs = 700;
  uint32_t tapGapMs = 350;  // max gap between taps of a multi-tap
  int maxTaps = 3;
  void press(uint32_t now);
  void release(uint32_t now);
  void cancel() { down_ = false; count_ = 0; }
  bool isDown() const { return down_; }
  Event poll(uint32_t now, int& taps);

 private:
  bool down_ = false, longFired_ = false;
  uint32_t downAt_ = 0, upAt_ = 0;
  int count_ = 0;
};

}  // namespace sixten
