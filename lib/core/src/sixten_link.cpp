#include "sixten_link.h"

#include <stdio.h>
#include <string.h>

namespace sixten {

const char* linkStateName(LinkState s) {
  switch (s) {
    case LinkState::Disconnected: return "disconnected";
    case LinkState::Connecting: return "connecting";
    case LinkState::Backoff: return "retrying";
    case LinkState::Handshake: return "handshake";
    case LinkState::Ready: return "ready";
    case LinkState::Failed: return "failed";
    case LinkState::Unsupported: return "unsupported";
  }
  return "?";
}

const char* connectFailName(ConnectFail f) {
  switch (f) {
    case ConnectFail::None: return "";
    case ConnectFail::NotFound: return "DSP not found";
    case ConnectFail::Error: return "connect failed";
    case ConnectFail::NoService: return "no AE30 service";
    case ConnectFail::Timeout: return "connect timed out";
    case ConnectFail::NoHandshake: return "no handshake reply";
  }
  return "?";
}

const char* reqResultName(ReqResult r) {
  switch (r) {
    case ReqResult::Ok: return "ok";
    case ReqResult::Rejected: return "rejected";
    case ReqResult::Failed: return "failed";
    case ReqResult::Unsupported: return "unsupported";
    case ReqResult::Cancelled: return "cancelled";
  }
  return "?";
}

Link::Link(Transport& t, LinkListener& l, const LinkConfig& cfg) : t_(t), l_(l), cfg_(cfg) {}

void Link::setState(LinkState s, const char* detail) {
  bool changed = s != state_ || strcmp(detail, detail_) != 0;
  state_ = s;
  snprintf(detail_, sizeof(detail_), "%s", detail ? detail : "");
  if (changed) l_.onLinkState(s, detail_);
}

bool Link::active() const {
  return state_ == LinkState::Connecting || state_ == LinkState::Backoff ||
         state_ == LinkState::Handshake || state_ == LinkState::Ready;
}

// ---- connection ---------------------------------------------------------------------------

void Link::open() {
  if (state_ == LinkState::Disconnected || state_ == LinkState::Failed) {
    attempt_ = 0;
    beginAttempt();
  }
}

void Link::close() {
  teardown();
  attempt_ = 0;
  if (state_ != LinkState::Unsupported) setState(LinkState::Disconnected, "closed");
  if (req_.active) complete(ReqResult::Cancelled, nullptr, 0, "link closed");
}

void Link::reset() {
  close();
  knownProid_ = 0;
  if (state_ == LinkState::Unsupported) setState(LinkState::Disconnected, "");
}

void Link::beginAttempt() {
  ++attempt_;
  ++stats_.connectAttempts;
  ++session_;
  parser_.reset();
  connected_ = false;
  ex_.active = false;
  char d[48];
  snprintf(d, sizeof d, "%s %u/%u", req_.cycle ? "reconnect" : "attempt", (unsigned)attempt_,
           (unsigned)cfg_.connectAttempts);
  deadline_ = now_ + cfg_.connectTimeoutMs;
  setState(LinkState::Connecting, d);
  t_.beginConnect(session_);
}

void Link::teardown() {
  connected_ = false;
  ex_.active = false;
  req_.sends = 0;
  ++session_;  // late events from the torn-down session are ignored
  t_.disconnect();
}

void Link::attemptFailed(ConnectFail why, const char* detail) {
  lastFail_ = why;
  teardown();
  if (attempt_ >= cfg_.connectAttempts) {
    setState(LinkState::Failed, detail);
    if (req_.active) {
      char d[64];
      snprintf(d, sizeof d, "could not connect: %s", detail);
      complete(ReqResult::Failed, nullptr, 0, d);
    }
    return;
  }
  uint8_t i = attempt_ ? attempt_ - 1 : 0;
  if (i > 4) i = 4;
  deadline_ = now_ + cfg_.backoffMs[i];
  setState(LinkState::Backoff, detail);
}

void Link::onConnected(uint32_t session) {
  if (session != session_ || state_ != LinkState::Connecting) return;  // stale
  connected_ = true;
  parser_.reset();
  hsAttempt_ = 0;
  setState(LinkState::Handshake, "");
  startExchange(BROADCAST, Cmd::DEV_INFO_GET, nullptr, 0, cfg_.handshakeTimeoutMs);
  ex_.ctx = Ctx::Handshake;
}

void Link::onConnectFailed(uint32_t session, ConnectFail why) {
  if (session != session_ || state_ != LinkState::Connecting) return;
  attemptFailed(why, connectFailName(why));
}

void Link::onDisconnected(uint32_t session) {
  if (session != session_) return;
  if (!connected_) {
    if (state_ == LinkState::Connecting) attemptFailed(ConnectFail::Error, "dropped while connecting");
    return;
  }
  ++stats_.drops;
  connected_ = false;
  if (state_ == LinkState::Handshake) {
    attemptFailed(ConnectFail::Error, "dropped during handshake");
  } else if (state_ == LinkState::Ready) {
    if (req_.active) {
      ex_.active = false;
      requestCycleFailed("link dropped");
    } else {
      teardown();
      setState(LinkState::Disconnected, "link dropped");
    }
  }
}

// ---- data path ----------------------------------------------------------------------------

void Link::onData(const uint8_t* data, size_t n) {
  if (!connected_) return;
  parser_.feed(data, n);
  Frame f;
  while (parser_.next(f)) onFrame(f);
}

void Link::onFrame(const Frame& f) {
  if (!ex_.active || f.cmd != ex_.expected) {
    ++stats_.unsolicited;  // late, duplicate or unrelated frame: never counts as a reply
    return;
  }
  Ctx ctx = ex_.ctx;
  ex_.active = false;
  gapUntil_ = now_ + cfg_.frameGapMs;
  if (ctx == Ctx::Handshake) {
    DeviceInfo info;
    if (!decDeviceInfo(f.payload, f.len, info)) {
      attemptFailed(ConnectFail::Error, "bad device-info reply");
      return;
    }
    bool proidOk = false;
    if (cfg_.allowedProid == PROID_AUTO) proidOk = isKnownProid(info.proid);
    else if (cfg_.allowedProid == 0) proidOk = (info.proid != 0 && info.proid != BROADCAST);
    else proidOk = (info.proid == cfg_.allowedProid);
    if (!proidOk || (knownProid_ && info.proid != knownProid_)) {
      char d[48];
      snprintf(d, sizeof d, "ProId %04X", (unsigned)info.proid);
      teardown();
      setState(LinkState::Unsupported, d);
      if (req_.active) complete(ReqResult::Unsupported, nullptr, 0, "unsupported device");
      return;
    }
    info_ = info;
    addr_ = info.proid;
    knownProid_ = info.proid;
    attempt_ = 0;
    req_.sends = 0;
    ++stats_.connects;
    setState(LinkState::Ready, "");
    l_.onLinkReady(info_);
    return;
  }
  // request reply
  if (f.cmd == Cmd::ACK && f.len >= 1 && f.payload[0] != 0) {
    ++stats_.rejected;
    char d[48];
    snprintf(d, sizeof d, "%s rejected (status %02X)", cmdName(req_.cmd), (unsigned)f.payload[0]);
    complete(ReqResult::Rejected, f.payload, f.len, d);
  } else {
    complete(ReqResult::Ok, f.payload, f.len, "");
  }
}

void Link::startExchange(uint16_t addr, uint16_t cmd, const uint8_t* p, size_t n, uint32_t timeout) {
  ex_.len = encodeFrame(addr, cmd, p, n, ex_.frame, sizeof ex_.frame);
  ex_.expected = expectedReply(cmd);
  ex_.sent = 0;
  ex_.waiting = false;
  ex_.timeout = timeout;
  ex_.nextChunkAt = due(gapUntil_) ? now_ : gapUntil_;
  ex_.active = true;
}

void Link::exchangeTick() {
  if (!ex_.active) return;
  if (!ex_.waiting) {
    if (!due(ex_.nextChunkAt)) return;
    size_t k = ex_.len - ex_.sent;
    if (k > cfg_.chunkSize) k = cfg_.chunkSize;
    if (!t_.write(ex_.frame + ex_.sent, k)) {
      ++stats_.writeFailures;
      onWriteFailed();
      return;
    }
    ex_.sent += k;
    if (ex_.sent >= ex_.len) {
      ++stats_.framesSent;
      ex_.waiting = true;
      ex_.deadline = now_ + ex_.timeout;
    } else {
      ex_.nextChunkAt = now_ + cfg_.chunkGapMs;
    }
    return;
  }
  if (due(ex_.deadline)) onExchangeTimeout();
}

void Link::onExchangeTimeout() {
  Ctx ctx = ex_.ctx;
  ex_.active = false;
  if (ctx == Ctx::Handshake) {
    if (++hsAttempt_ < cfg_.handshakeAttempts) {
      startExchange(BROADCAST, Cmd::DEV_INFO_GET, nullptr, 0, cfg_.handshakeTimeoutMs);
      ex_.ctx = Ctx::Handshake;
    } else {
      attemptFailed(ConnectFail::NoHandshake, "no handshake reply");
    }
    return;
  }
  ++stats_.timeouts;
  snprintf(req_.lastErr, sizeof req_.lastErr, "no reply to %s", cmdName(req_.cmd));
  if (req_.sends <= cfg_.resends) {
    pauseUntil_ = now_ + cfg_.lateReplyWaitMs;
    pausing_ = true;
  } else {
    requestCycleFailed(req_.lastErr);
  }
}

void Link::onWriteFailed() {
  Ctx ctx = ex_.ctx;
  ex_.active = false;
  if (ctx == Ctx::Handshake) {
    attemptFailed(ConnectFail::Error, "write failed");
    return;
  }
  snprintf(req_.lastErr, sizeof req_.lastErr, "write failed (%s)", cmdName(req_.cmd));
  if (connected_ && req_.sends <= cfg_.resends) {
    pauseUntil_ = now_ + cfg_.lateReplyWaitMs;
    pausing_ = true;
  } else {
    requestCycleFailed(req_.lastErr);
  }
}

// ---- requests -----------------------------------------------------------------------------

bool Link::submit(uint16_t cmd, const uint8_t* payload, size_t n, uint32_t tag) {
  if (req_.active || state_ == LinkState::Unsupported || n > sizeof req_.payload) return false;
  req_.active = true;
  req_.cmd = cmd;
  if (n) memcpy(req_.payload, payload, n);
  req_.len = n;
  req_.tag = tag;
  req_.sends = 0;
  req_.cycle = 0;
  req_.lastErr[0] = 0;
  pausing_ = false;
  ++stats_.commands;
  if (state_ == LinkState::Disconnected || state_ == LinkState::Failed) open();
  return true;
}

void Link::sendRequest() {
  if (req_.sends) ++stats_.resends;
  ++req_.sends;
  pausing_ = false;
  startExchange(addr_, req_.cmd, req_.payload, req_.len,
                isMulti(req_.cmd) ? cfg_.timeoutMultiMs : cfg_.timeoutSingleMs);
  ex_.ctx = Ctx::Request;
}

void Link::requestCycleFailed(const char* why) {
  char reason[48];
  snprintf(reason, sizeof reason, "%s", why);
  ++req_.cycle;
  pausing_ = false;
  teardown();
  if (req_.cycle > cfg_.reconnectCycles) {
    setState(LinkState::Disconnected, reason);
    complete(ReqResult::Failed, nullptr, 0, reason);
    return;
  }
  // rebuild the BLE link, redo the handshake, then retry the same command
  attempt_ = 0;
  beginAttempt();
}

void Link::complete(ReqResult r, const uint8_t* reply, uint16_t len, const char* detail) {
  Completion c{req_.tag, req_.cmd, r, reply, len, detail};
  req_.active = false;
  pausing_ = false;
  l_.onCompletion(c);  // may submit() the next command
}

// ---- clock --------------------------------------------------------------------------------

void Link::tick(uint32_t nowMs) {
  now_ = nowMs;
  switch (state_) {
    case LinkState::Connecting:
      if (due(deadline_)) attemptFailed(ConnectFail::Timeout, "connect timed out");
      break;
    case LinkState::Backoff:
      if (due(deadline_)) beginAttempt();
      break;
    case LinkState::Handshake:
      exchangeTick();
      break;
    case LinkState::Ready:
      if (req_.active && !ex_.active && (!pausing_ || due(pauseUntil_))) sendRequest();
      exchangeTick();
      break;
    default:
      break;
  }
}

}  // namespace sixten
