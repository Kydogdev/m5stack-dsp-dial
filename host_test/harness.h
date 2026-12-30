// Host-side test harness: a virtual clock, a fake transport and a tiny fake DSP.
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <string>
#include <vector>

#include "sixten_link.h"
#include "sixten_protocol.h"
#include "sixten_remote.h"

using namespace sixten;

extern int g_fail, g_pass;
#define CHECK(c)                                                         \
  do {                                                                   \
    if (c) ++g_pass;                                                     \
    else { ++g_fail; printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } \
  } while (0)
#define CHECK_EQ(a, b)                                                                     \
  do {                                                                                     \
    long long _a = (long long)(a), _b = (long long)(b);                                    \
    if (_a == _b) ++g_pass;                                                                \
    else { ++g_fail; printf("  FAIL %s:%d: %s == %s (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b, _a, _b); } \
  } while (0)

typedef std::vector<uint8_t> Bytes;

inline Bytes hexb(const char* s) {
  Bytes b;
  unsigned v;
  while (*s) {
    while (*s == ' ') ++s;
    if (!*s) break;
    sscanf(s, "%2x", &v);
    b.push_back((uint8_t)v);
    s += 2;
  }
  return b;
}

// Speaks the device side for the commands the remote uses.
struct FakeDsp {
  uint16_t proid = 0xF135;
  uint8_t b1 = 0x10;
  ChannelGain master{-2000, false, false};
  ChannelGain gains[12];
  uint8_t numChannels = 10;
  uint8_t current = 2;
  int dropReplies = 0;     // swallow this many replies
  bool silent = false;     // never answer
  int rejectSets = 0;      // answer the next N sets with ACK 01
  int loseFrames = 0;      // the next N frames never arrive (corrupted on air)
  int counts[0x2100] = {};
  std::vector<std::pair<uint16_t, Bytes>> rx;  // every frame received
  FrameParser parser;

  FakeDsp() {
    for (int i = 0; i < 12; ++i) gains[i] = ChannelGain{(int16_t)(-100 * i), false, false};
  }

  // returns the reply frame bytes (empty = no reply)
  Bytes handle(const Frame& f) {
    if (loseFrames > 0) { --loseFrames; return Bytes(); }
    rx.push_back({f.cmd, Bytes(f.payload, f.payload + f.len)});
    if (f.cmd < 0x2100) counts[f.cmd]++;
    if (f.addr != proid && f.addr != BROADCAST) return Bytes();
    Bytes p;
    uint16_t cmd = f.cmd;
    auto s16 = [&](int16_t v) { p.push_back((uint8_t)(v & 0xFF)); p.push_back((uint8_t)((uint16_t)v >> 8)); };
    switch (f.cmd) {
      case Cmd::DEV_INFO_GET:
        p = {(uint8_t)(proid & 0xFF), (uint8_t)(proid >> 8), 1, 1, 0, 15, 25, 9, 3};
        break;
      case Cmd::MASTERVOL_GET:
        s16(master.gainCdb); p.push_back(master.mute); p.push_back(master.phase);
        break;
      case Cmd::GAIN_MULTI_GET: {
        uint8_t want = (f.len >= 2 && f.payload[1] <= numChannels) ? f.payload[1] : numChannels;
        p.push_back(f.payload[0]); p.push_back(want);
        for (uint8_t i = 0; i < want; ++i) {
          s16(gains[i].gainCdb); p.push_back(gains[i].mute); p.push_back(gains[i].phase);
        }
        break;
      }
      case Cmd::PRESET_INFO_GET:
        p = {2, current, 0xFF, 0x00};
        break;
      case Cmd::VOLTAGE_GET:
        s16(1384);  // 13.84 V
        break;
      case Cmd::PRESET_NAME_MULTI_GET: {
        p.push_back(8);
        for (int i = 0; i < 8; ++i) {
          p.push_back((uint8_t)i);
          char nm[21];
          memset(nm, ' ', 20);
          if (i == 1) memset(nm, 0, 20);  // the real DSP NUL-pads idx 1
          else if (i == 3) memcpy(nm, "Night", 5);
          else if (i >= 2) nm[0] = (char)('0' + i - 1);
          p.insert(p.end(), nm, nm + 20);
        }
        break;
      }
      default:
        if (isSetCmd(f.cmd)) {
          cmd = Cmd::ACK;
          if (rejectSets > 0) { --rejectSets; p = {1}; break; }
          if (f.cmd == Cmd::MASTERVOL_SET && f.len >= 4) {
            master.gainCdb = (int16_t)(f.payload[0] | f.payload[1] << 8);
            master.mute = f.payload[2]; master.phase = f.payload[3];
          } else if (f.cmd == Cmd::GAIN_SET && f.len >= 6 && f.payload[1] < numChannels) {
            auto& g = gains[f.payload[1]];
            g.gainCdb = (int16_t)(f.payload[2] | f.payload[3] << 8);
            g.mute = f.payload[4]; g.phase = f.payload[5];
          } else if (f.cmd == Cmd::PRESET_LOAD && f.len >= 1) {
            current = f.payload[0];
            for (int i = 0; i < numChannels; ++i) gains[i].gainCdb = (int16_t)(-100 * current);
          }
          p = {0};
        } else {
          return Bytes();
        }
    }
    if (silent) return Bytes();
    if (dropReplies > 0) { --dropReplies; return Bytes(); }
    Bytes out(MAX_FRAME);
    size_t n = encodeFrame(proid, cmd, p.data(), p.size(), out.data(), out.size(), b1++);
    out.resize(n);
    return out;
  }
};

struct Write { uint32_t at; Bytes data; };

class Harness : public Transport {
 public:
  enum ConnMode { CONN_OK, CONN_FAIL, CONN_NOTFOUND, CONN_HANG };
  uint32_t now = 1000;
  FakeDsp dsp;
  Link* link = nullptr;
  Remote* remote = nullptr;
  ConnMode connMode = CONN_OK;
  uint32_t connectDelay = 300;
  uint32_t replyLatency = 30;
  int failWriteAt = -1;  // fail the Nth write (0-based count of all writes)
  int writeCount = 0;
  bool connected = false;
  uint32_t session = 0;
  int beginConnects = 0, disconnects = 0;
  std::vector<Write> writes;
  FrameParser rx;

  struct Ev { uint32_t at; int type; uint32_t session; Bytes data; };
  enum { EV_CONNECTED, EV_CONNFAIL, EV_NOTIFY, EV_DROP };
  std::vector<Ev> evs;

  void beginConnect(uint32_t s) override {
    ++beginConnects;
    session = s;
    connected = false;
    if (connMode == CONN_HANG) return;
    evs.push_back({now + connectDelay, connMode == CONN_OK ? EV_CONNECTED : EV_CONNFAIL, s,
                   Bytes(1, connMode == CONN_NOTFOUND ? 1 : 0)});
  }
  bool write(const uint8_t* d, size_t n) override {
    int idx = writeCount++;
    if (!connected) return false;
    if (idx == failWriteAt) return false;
    writes.push_back({now, Bytes(d, d + n)});
    rx.feed(d, n);
    Frame f;
    while (rx.next(f)) {
      Bytes r = dsp.handle(f);
      if (r.empty()) continue;
      // DSP style: 20-byte notifications, last one zero padded
      for (size_t i = 0; i < r.size(); i += 20) {
        Bytes c(20, 0);
        memcpy(c.data(), r.data() + i, r.size() - i < 20 ? r.size() - i : 20);
        evs.push_back({now + replyLatency, EV_NOTIFY, session, c});
      }
    }
    return true;
  }
  void disconnect() override {
    ++disconnects;
    connected = false;
    rx.reset();
    session = 0;
  }
  void dropLink() {
    if (connected) evs.push_back({now, EV_DROP, session, Bytes()});
  }

  void step() {
    ++now;
    for (size_t i = 0; i < evs.size();) {
      if ((int32_t)(now - evs[i].at) >= 0) {
        Ev e = evs[i];
        evs.erase(evs.begin() + i);
        if (e.session != session) continue;  // stale
        switch (e.type) {
          case EV_CONNECTED: connected = true; link->onConnected(e.session); break;
          case EV_CONNFAIL:
            link->onConnectFailed(e.session, e.data[0] ? ConnectFail::NotFound : ConnectFail::Error);
            break;
          case EV_NOTIFY: if (connected) link->onData(e.data.data(), e.data.size()); break;
          case EV_DROP: connected = false; link->onDisconnected(e.session); break;
        }
      } else {
        ++i;
      }
    }
    link->tick(now);
    if (remote) remote->tick(now);
  }
  void run(uint32_t ms) { for (uint32_t i = 0; i < ms; ++i) step(); }
  template <class F> bool runUntil(F cond, uint32_t maxMs) {
    for (uint32_t i = 0; i < maxMs; ++i) { if (cond()) return true; step(); }
    return cond();
  }
  // decoded frames written by the host
  std::vector<Frame> sentFrames() {
    std::vector<Frame> out;
    FrameParser p;
    for (auto& w : writes) {
      p.feed(w.data.data(), w.data.size());
      Frame f;
      while (p.next(f)) out.push_back(f);
    }
    return out;
  }
  int sentCount(uint16_t cmd) {
    int n = 0;
    for (auto& f : sentFrames()) n += f.cmd == cmd;
    return n;
  }
};

// Listener that records completions (for link-only tests).
struct Recorder : LinkListener {
  std::vector<Completion> done;
  std::vector<Bytes> replies;
  std::vector<LinkState> states;
  void onLinkState(LinkState s, const char*) override { states.push_back(s); }
  void onCompletion(const Completion& c) override {
    done.push_back(c);
    replies.push_back(Bytes(c.reply, c.reply + c.replyLen));
  }
};
