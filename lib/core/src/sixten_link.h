// Reliable request/response session over an unreliable BLE transport.
// Non-blocking port of sixten-tool/sixten/link.py: call tick(now) often from ONE thread
// and feed it transport events from that same thread.
//
// Guarantees (PROTOCOL.md 6.4):
//  - nothing is written before the transport reports "connected", which it may only do
//    after the AE02 CCCD write has been acknowledged;
//  - the 0x0003 broadcast handshake runs first; only ProId 0xF135 is accepted, anything
//    else ends in Unsupported and nothing more is sent;
//  - exactly one command in flight; a get is only answered by the same cmd, a set only by
//    ACK 0x0001 (status byte 00 = OK, anything else = Rejected, never retried);
//  - frames go out in 20-byte chunks, chunkGap apart; a failed chunk write resends the
//    whole frame;
//  - no reply: resend (2x), then rebuild the BLE link and try again, then report Failed.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "sixten_protocol.h"

namespace sixten {

enum class LinkState : uint8_t {
  Disconnected,  // idle, no connection (open() or submit() starts one)
  Connecting,    // transport connect in progress (includes scan, discovery, CCCD)
  Backoff,       // waiting before the next connect attempt
  Handshake,     // connected, DEV_INFO broadcast in progress
  Ready,         // handshake done, commands can flow
  Failed,        // gave up connecting (see lastConnectFail()); open() retries
  Unsupported,   // device answered with a ProId other than 0xF135; nothing is sent
};
const char* linkStateName(LinkState s);

enum class ConnectFail : uint8_t { None, NotFound, Error, NoService, Timeout, NoHandshake };
const char* connectFailName(ConnectFail f);

enum class ReqResult : uint8_t { Ok, Rejected, Failed, Unsupported, Cancelled };
const char* reqResultName(ReqResult r);

class Transport {
 public:
  virtual ~Transport() {}
  // Start an asynchronous connect for `session`: find the DSP, connect, discover AE30,
  // subscribe to AE02 and wait for the CCCD write to be acknowledged. Then report
  // Link::onConnected(session) or Link::onConnectFailed(session, why) - later, from the
  // thread that runs Link::tick, never from inside this call.
  virtual void beginConnect(uint32_t session) = 0;
  // Queue one chunk as Write Without Response on AE01. False if it was not accepted.
  virtual bool write(const uint8_t* data, size_t n) = 0;
  // Drop any connection or connect attempt. Safe at any time; must not call back.
  virtual void disconnect() = 0;
};

struct Completion {
  uint32_t tag;
  uint16_t cmd;
  ReqResult result;
  const uint8_t* reply;  // reply payload (valid only during the callback)
  uint16_t replyLen;
  const char* detail;    // human-readable reason for non-Ok results
};

class LinkListener {
 public:
  virtual ~LinkListener() {}
  virtual void onLinkState(LinkState s, const char* detail) { (void)s; (void)detail; }
  virtual void onLinkReady(const DeviceInfo& info) { (void)info; }
  virtual void onCompletion(const Completion& c) = 0;
};

struct LinkConfig {
  uint32_t connectTimeoutMs = 15000;
  uint8_t connectAttempts = 4;  // per open(); "connect when used" so give up fairly soon
  uint32_t backoffMs[5] = {500, 1000, 2000, 3000, 4000};
  uint8_t handshakeAttempts = 5;
  uint32_t handshakeTimeoutMs = 1500;
  uint32_t timeoutSingleMs = 2000;
  uint32_t timeoutMultiMs = 3500;
  uint8_t resends = 2;          // per connection: 3 sends total
  uint8_t reconnectCycles = 1;  // BLE-level rebuilds for one command before giving up
  uint32_t chunkGapMs = 15;
  uint32_t frameGapMs = 30;
  uint32_t lateReplyWaitMs = 200;  // after a timeout, let a late reply arrive and be discarded
  size_t chunkSize = 20;
  uint16_t allowedProid = PROID_AUTO;  // PROID_AUTO = SixTen (F135) + Six12 (F137), 0 = any non-zero
};

struct LinkStats {
  uint32_t connectAttempts = 0, connects = 0, drops = 0, timeouts = 0, resends = 0,
           writeFailures = 0, unsolicited = 0, commands = 0, framesSent = 0, rejected = 0;
};

class Link {
 public:
  Link(Transport& t, LinkListener& l, const LinkConfig& cfg = LinkConfig());

  void tick(uint32_t nowMs);
  void setConnectTimeout(uint32_t ms) { cfg_.connectTimeoutMs = ms; }
  void setAllowedProid(uint16_t proid) { cfg_.allowedProid = proid; }
  void open();   // connect if not connected
  void close();  // disconnect; cancels any request (reported as Cancelled)
  void reset();  // like close(), and also forget Unsupported / the remembered ProId

  // One command at a time. Returns false if a command is already in flight or the
  // device is unsupported. Connects first if needed.
  bool submit(uint16_t cmd, const uint8_t* payload, size_t n, uint32_t tag);
  bool busy() const { return req_.active; }
  bool ready() const { return state_ == LinkState::Ready; }
  // True while connected or trying to connect.
  bool active() const;

  LinkState state() const { return state_; }
  const char* detail() const { return detail_; }
  ConnectFail lastConnectFail() const { return lastFail_; }
  const DeviceInfo& info() const { return info_; }
  const LinkStats& stats() const { return stats_; }
  const FrameParser& parser() const { return parser_; }

  // ---- transport events (same thread as tick) ----
  void onConnected(uint32_t session);
  void onConnectFailed(uint32_t session, ConnectFail why);
  void onDisconnected(uint32_t session);
  void onData(const uint8_t* data, size_t n);

 private:
  enum class Ctx : uint8_t { None, Handshake, Request };
  void setState(LinkState s, const char* detail = "");
  void beginAttempt();
  void attemptFailed(ConnectFail why, const char* detail);
  void teardown();
  void startExchange(uint16_t addr, uint16_t cmd, const uint8_t* p, size_t n, uint32_t timeout);
  void exchangeTick();
  void onExchangeTimeout();
  void onWriteFailed();
  void onFrame(const Frame& f);
  void sendRequest();
  void requestCycleFailed(const char* why);
  void complete(ReqResult r, const uint8_t* reply, uint16_t len, const char* detail);
  bool due(uint32_t t) const { return (int32_t)(now_ - t) >= 0; }

  Transport& t_;
  LinkListener& l_;
  LinkConfig cfg_;
  LinkState state_ = LinkState::Disconnected;
  char detail_[64] = "";
  ConnectFail lastFail_ = ConnectFail::None;
  uint32_t now_ = 0;
  uint32_t session_ = 0;
  bool connected_ = false;
  uint8_t attempt_ = 0;
  uint8_t hsAttempt_ = 0;
  uint32_t deadline_ = 0;  // Connecting / Backoff deadline
  uint32_t gapUntil_ = 0;
  bool pausing_ = false;      // request: waiting lateReplyWait before a resend
  uint32_t pauseUntil_ = 0;
  uint16_t addr_ = BROADCAST;
  DeviceInfo info_;
  uint16_t knownProid_ = 0;
  FrameParser parser_;
  LinkStats stats_;

  struct Exchange {
    bool active = false;
    Ctx ctx = Ctx::None;
    uint16_t expected = 0;
    uint8_t frame[MAX_FRAME];
    size_t len = 0;
    size_t sent = 0;  // bytes written so far
    bool waiting = false;
    uint32_t nextChunkAt = 0;
    uint32_t deadline = 0;
    uint32_t timeout = 0;
  } ex_;

  struct Request {
    bool active = false;
    uint16_t cmd = 0;
    uint8_t payload[64];
    size_t len = 0;
    uint32_t tag = 0;
    uint8_t sends = 0;   // sends in the current connection cycle
    uint8_t cycle = 0;   // BLE rebuilds so far
    char lastErr[48] = "";
  } req_;
};

}  // namespace sixten
