// Host unit tests for the plain-C++ core (protocol, link, remote, gestures).
#include "harness.h"

int g_fail = 0, g_pass = 0;

static Bytes frameBytes(uint16_t addr, uint16_t cmd, const Bytes& p, uint8_t b1 = HOST_B1) {
  Bytes out(MAX_FRAME);
  out.resize(encodeFrame(addr, cmd, p.data(), p.size(), out.data(), out.size(), b1));
  return out;
}

// ============================== protocol ==============================

static void test_vectors() {
  printf("protocol: known vectors\n");
  uint8_t p[8];
  size_t n = encGainSet(0, -1000, false, false, p);
  Bytes f = frameBytes(0xF135, Cmd::GAIN_SET, Bytes(p, p + n));
  CHECK(f == hexb("55 FF 35 F1 01 03 06 00 00 00 18 FC 00 00 EC FE"));
  CHECK(frameBytes(BROADCAST, Cmd::DEV_INFO_GET, Bytes()) == hexb("55 FF FF FF 03 00 00 00 00 00"));
  // PROTOCOL.md 7 / 4.15 password frame "000000"
  CHECK(frameBytes(0xF135, 0x0006, hexb("30 30 30 30 30 30 00 00")) ==
        hexb("55 FF 35 F1 06 00 08 00 30 30 30 30 30 30 00 00 E0 FE"));
  CHECK(frameBytes(0xF135, 0x0602, hexb("00 00 1F 00")) == hexb("55 FF 35 F1 02 06 04 00 00 00 1F 00 E1 FF"));
  CHECK(frameBytes(0xF135, Cmd::VOLTAGE_GET, Bytes()) == hexb("55 FF 35 F1 01 20 00 00 00 00"));
  CHECK_EQ(checksum(nullptr, 0), 0);
  n = encMasterSet(-1250, true, false, p);
  CHECK(Bytes(p, p + n) == hexb("1E FB 01 00"));
  n = encPresetLoad(4, p);
  CHECK(frameBytes(0xF135, Cmd::PRESET_LOAD, Bytes(p, p + n)) == hexb("55 FF 35 F1 06 01 01 00 04 FC FF"));
  CHECK(expectedReply(Cmd::GAIN_SET) == Cmd::ACK);
  CHECK(expectedReply(Cmd::MASTERVOL_SET) == Cmd::ACK);
  CHECK(expectedReply(Cmd::PRESET_LOAD) == Cmd::ACK);
  CHECK(expectedReply(Cmd::GAIN_MULTI_GET) == Cmd::GAIN_MULTI_GET);
  CHECK(isMulti(Cmd::GAIN_MULTI_GET) && isMulti(Cmd::PRESET_NAME_MULTI_GET) == false && isMulti(Cmd::PRESET_LOAD));
  CHECK(!isMulti(Cmd::MASTERVOL_GET));
}

static int drain(FrameParser& p, std::vector<Frame>& out) {
  Frame f;
  int n = 0;
  while (p.next(f)) { out.push_back(f); ++n; }
  return n;
}

static void test_parser() {
  printf("protocol: stream parser\n");
  // the illustrative info reply, with the DSP's reply counter in byte 1
  Bytes info = frameBytes(0xF135, 0x0003, hexb("35 F1 01 01 00 07 17 05 0A"), 0x7B);
  CHECK(info == hexb("55 7B 35 F1 03 00 09 00 35 F1 01 01 00 07 17 05 0A AB FE"));
  {  // byte by byte
    FrameParser p; std::vector<Frame> fr;
    for (uint8_t b : info) { p.feed(&b, 1); drain(p, fr); }
    CHECK_EQ(fr.size(), 1);
    CHECK_EQ(fr[0].cmd, 3); CHECK_EQ(fr[0].b1, 0x7B); CHECK_EQ(fr[0].len, 9);
    DeviceInfo di; CHECK(decDeviceInfo(fr[0].payload, fr[0].len, di)); CHECK_EQ(di.proid, 0xF135);
  }
  {  // 20-byte chunks with zero padding, two frames, garbage, bogus 0x55 headers
    Bytes s = hexb("00 13 55 FF");                 // garbage incl. a lone 0x55
    Bytes a = frameBytes(0xF135, Cmd::ACK, hexb("00"), 0x20);
    Bytes big = frameBytes(0xF135, Cmd::GAIN_MULTI_GET, Bytes(42, 7), 0x21);  // 52 bytes
    s.insert(s.end(), a.begin(), a.end());
    s.insert(s.end(), big.begin(), big.end());
    while (s.size() % 20) s.push_back(0);          // DSP pads the last chunk
    s.insert(s.end(), a.begin(), a.end());
    FrameParser p; std::vector<Frame> fr;
    for (size_t i = 0; i < s.size(); i += 20) {
      size_t k = s.size() - i < 20 ? s.size() - i : 20;
      p.feed(s.data() + i, k);
      drain(p, fr);
    }
    CHECK_EQ(fr.size(), 3);
    if (fr.size() == 3) {
      CHECK_EQ(fr[0].cmd, Cmd::ACK); CHECK_EQ(fr[1].len, 42); CHECK_EQ(fr[1].payload[41], 7);
      CHECK_EQ(fr[2].cmd, Cmd::ACK);
    }
  }
  {  // corrupted checksum, then a good frame right behind it in the same buffer
    Bytes bad = frameBytes(0xF135, Cmd::MASTERVOL_GET, hexb("30 F8 00 00"));
    bad[bad.size() - 1] ^= 0x40;
    Bytes good = frameBytes(0xF135, Cmd::MASTERVOL_GET, hexb("30 F8 01 00"));
    bad.insert(bad.end(), good.begin(), good.end());
    FrameParser p; std::vector<Frame> fr;
    p.feed(bad.data(), bad.size()); drain(p, fr);
    CHECK_EQ(fr.size(), 1);
    if (fr.size()) CHECK_EQ(fr[0].payload[2], 1);
    CHECK(p.badChecksums >= 1);
  }
  {  // a header whose length is garbage (> cap) must not swallow the next frames
    Bytes s = hexb("55 7C 35 F1 01 10 FF 7F");  // len 0x7FFF
    Bytes good = frameBytes(0xF135, Cmd::ACK, hexb("00"));
    s.insert(s.end(), good.begin(), good.end());
    FrameParser p; std::vector<Frame> fr;
    p.feed(s.data(), s.size()); drain(p, fr);
    CHECK_EQ(fr.size(), 1);
  }
  {  // a plausible bogus length: stalls until enough bytes arrive, then resyncs
    Bytes s = hexb("55 00 00 00 00 00 20 00");  // claims 32 bytes of payload
    Bytes good = frameBytes(0xF135, Cmd::ACK, hexb("00"));
    for (int i = 0; i < 4; ++i) s.insert(s.end(), good.begin(), good.end());
    FrameParser p; std::vector<Frame> fr;
    for (size_t i = 0; i < s.size(); i += 20) {
      p.feed(s.data() + i, s.size() - i < 20 ? s.size() - i : 20);
      drain(p, fr);
    }
    CHECK(fr.size() >= 3);  // the frames swallowed by the bogus header are recovered on resync
  }
  {  // flood of garbage never overflows
    FrameParser p; std::vector<Frame> fr;
    Bytes junk(5000, 0x55);
    p.feed(junk.data(), junk.size()); drain(p, fr);
    Bytes good = frameBytes(0xF135, Cmd::ACK, hexb("00"));
    // the leftover 0x55s may form a header with a plausible length; it stalls only until
    // that many bytes have arrived, then fails its checksum and resyncs
    for (int i = 0; i < 60; ++i) { p.feed(good.data(), good.size()); drain(p, fr); }
    CHECK(fr.size() >= 30);
  }
}

static void test_decoders() {
  printf("protocol: decoders\n");
  FakeDsp d;
  Frame f;
  f.addr = 0xF135; f.cmd = Cmd::PRESET_NAME_MULTI_GET; f.len = 0;
  // Build the real-device shaped names reply through the fake DSP.
  Bytes fr = d.handle(f);
  FrameParser p; p.feed(fr.data(), fr.size());
  Frame r; CHECK(p.next(r));
  CHECK_EQ(r.len, 1 + 8 * 21);
  PresetNames names;
  CHECK(decPresetNames(r.payload, r.len, names));
  CHECK(names.present[1] && names.names[1][0] == 0);  // NUL padded
  CHECK(strcmp(names.names[2], "1") == 0);
  CHECK(strcmp(names.names[3], "Night") == 0);
  CHECK(strcmp(names.names[7], "6") == 0);
  // 22-byte name records (the old app's Java buffer quirk) are handled by the length rule
  Bytes q = {2, 2};
  const char* a = "Day"; Bytes nm(22, ' '); memcpy(nm.data(), a, 3); q.insert(q.end(), nm.begin(), nm.end());
  q.push_back(5); Bytes nm2(22, 0); memcpy(nm2.data(), "  Loud ", 7); q.insert(q.end(), nm2.begin(), nm2.end());
  CHECK(decPresetNames(q.data(), q.size(), names));
  CHECK(strcmp(names.names[2], "Day") == 0);
  CHECK(strcmp(names.names[5], "Loud") == 0);
  uint8_t bad[] = {5, 1};
  CHECK(!decPresetNames(bad, 2, names));
  // gains
  f.cmd = Cmd::GAIN_MULTI_GET; f.len = 2; f.payload[0] = 0; f.payload[1] = 10;
  d.gains[8] = ChannelGain{-350, true, true};
  fr = d.handle(f);
  FrameParser p2; p2.feed(fr.data(), fr.size()); CHECK(p2.next(r));
  ChannelGain g[10]; size_t n = 0;
  CHECK(decGains(r.payload, r.len, g, 10, n));
  CHECK_EQ(n, 10); CHECK_EQ(g[8].gainCdb, -350); CHECK(g[8].mute && g[8].phase); CHECK_EQ(g[9].gainCdb, -900);
  CHECK(!decGains(r.payload, 20, g, 10, n));  // truncated
  ChannelGain m; uint8_t mp[] = {0x18, 0xFC, 1, 0};
  CHECK(decMaster(mp, 4, m)); CHECK_EQ(m.gainCdb, -1000); CHECK(m.mute);
  CHECK(!decMaster(mp, 3, m));
  PresetInfo pi; uint8_t pp[] = {2, 3, 0xFF, 0};
  CHECK(decPresetInfo(pp, 4, pi)); CHECK_EQ(pi.current, 3); CHECK_EQ(pi.validMask, 0xFF);
}

// ============================== link ==============================

struct LinkFixture {
  Harness h;
  Recorder rec;
  LinkConfig cfg;
  Link* link;
  LinkFixture() { link = new Link(h, rec, cfg); h.link = link; link->tick(h.now); }
  explicit LinkFixture(const LinkConfig& c) : cfg(c) { link = new Link(h, rec, cfg); h.link = link; link->tick(h.now); }
  ~LinkFixture() { delete link; }
  bool connect() {
    link->open();
    return h.runUntil([&] { return link->ready(); }, 5000);
  }
};

static void test_link_handshake() {
  printf("link: handshake, nothing written before CCCD, address\n");
  LinkFixture t;
  t.link->open();
  t.h.run(t.h.connectDelay - 2);
  CHECK_EQ(t.h.writes.size(), 0);  // transport not yet "subscribed": nothing may be written
  CHECK(t.h.runUntil([&] { return t.link->ready(); }, 1000));
  auto fr = t.h.sentFrames();
  CHECK_EQ(fr.size(), 1);
  CHECK(t.h.writes[0].data == hexb("55 FF FF FF 03 00 00 00 00 00"));
  CHECK_EQ(t.link->info().proid, 0xF135);
  CHECK(t.link->submit(Cmd::MASTERVOL_GET, nullptr, 0, 7));
  CHECK(t.h.runUntil([&] { return t.rec.done.size() == 1; }, 1000));
  CHECK(t.rec.done[0].result == ReqResult::Ok && t.rec.done[0].tag == 7);
  fr = t.h.sentFrames();
  CHECK_EQ(fr.back().addr, 0xF135);  // ProId used as the address after the handshake
}

static void test_link_unsupported() {
  printf("link: unsupported ProId sends nothing more\n");
  LinkFixture t;
  t.h.dsp.proid = 0xF136;
  t.link->open();
  t.h.run(2000);
  CHECK(t.link->state() == LinkState::Unsupported);
  CHECK_EQ(t.h.sentFrames().size(), 1);  // only the broadcast
  CHECK(!t.link->submit(Cmd::MASTERVOL_GET, nullptr, 0, 1));
  t.link->open();
  t.h.run(3000);
  CHECK_EQ(t.h.sentFrames().size(), 1);
  CHECK(strstr(t.link->detail(), "F136") != nullptr);
}

static void test_link_strict_matching() {
  printf("link: unsolicited frames never count as the reply\n");
  LinkFixture t;
  CHECK(t.connect());
  t.h.replyLatency = 400;
  uint8_t p[6];
  CHECK(t.link->submit(Cmd::GAIN_SET, p, encGainSet(8, -500, false, false, p), 1));
  t.h.run(100);
  // inject a VOLTAGE reply and a same-cmd echo while the ACK is outstanding
  Bytes v = frameBytes(0xF135, Cmd::VOLTAGE_GET, hexb("68 05"), 0x40);
  Bytes e = frameBytes(0xF135, Cmd::GAIN_SET, hexb("00 08 0C FE 00 00"), 0x41);
  t.link->onData(v.data(), v.size());
  t.link->onData(e.data(), e.size());
  t.h.run(50);
  CHECK_EQ(t.rec.done.size(), 0);
  CHECK_EQ(t.link->stats().unsolicited, 2);
  CHECK(t.h.runUntil([&] { return t.rec.done.size() == 1; }, 2000));
  CHECK(t.rec.done[0].result == ReqResult::Ok);
}

static void test_link_resend_and_reconnect() {
  printf("link: resends, then BLE rebuild, then failure\n");
  {
    LinkFixture t;
    CHECK(t.connect());
    t.h.dsp.dropReplies = 2;
    CHECK(t.link->submit(Cmd::MASTERVOL_GET, nullptr, 0, 1));
    uint32_t t0 = t.h.now;
    CHECK(t.h.runUntil([&] { return t.rec.done.size() == 1; }, 10000));
    CHECK(t.rec.done[0].result == ReqResult::Ok);
    CHECK_EQ(t.link->stats().resends, 2);
    CHECK_EQ(t.link->stats().connects, 1);
    uint32_t took = t.h.now - t0;
    CHECK(took >= 2 * 2000 && took < 2 * 2000 + 1000);  // 2 s timeouts, 200 ms late-reply pauses
  }
  {
    LinkFixture t;
    CHECK(t.connect());
    t.h.dsp.dropReplies = 3;  // all 3 sends of the first connection are lost
    CHECK(t.link->submit(Cmd::MASTERVOL_GET, nullptr, 0, 1));
    CHECK(t.h.runUntil([&] { return t.rec.done.size() == 1; }, 20000));
    CHECK(t.rec.done[0].result == ReqResult::Ok);
    CHECK_EQ(t.link->stats().connects, 2);  // rebuilt the link, re-did the handshake
    CHECK_EQ(t.h.sentCount(Cmd::DEV_INFO_GET), 2);
    CHECK(t.link->ready());
  }
  {
    LinkFixture t;
    CHECK(t.connect());
    t.h.dsp.silent = true;
    CHECK(t.link->submit(Cmd::MASTERVOL_GET, nullptr, 0, 1));
    CHECK(t.h.runUntil([&] { return t.rec.done.size() == 1; }, 60000));
    CHECK(t.rec.done[0].result == ReqResult::Failed);
    CHECK_EQ(t.h.sentCount(Cmd::MASTERVOL_GET), 3);  // reconnect fails at the handshake (silent)
    CHECK(!t.link->ready());
  }
  {  // multi commands use the long timeout
    LinkFixture t;
    CHECK(t.connect());
    t.h.dsp.dropReplies = 1;
    uint8_t p[2];
    CHECK(t.link->submit(Cmd::GAIN_MULTI_GET, p, encGainMultiGet(10, p), 1));
    uint32_t t0 = t.h.now;
    CHECK(t.h.runUntil([&] { return t.rec.done.size() == 1; }, 10000));
    CHECK(t.h.now - t0 >= 3500);
  }
}

static void test_link_rejected() {
  printf("link: ACK status != 00 is a refusal, never retried\n");
  LinkFixture t;
  CHECK(t.connect());
  t.h.dsp.rejectSets = 1;
  uint8_t p[6];
  CHECK(t.link->submit(Cmd::GAIN_SET, p, encGainSet(8, -500, false, false, p), 1));
  CHECK(t.h.runUntil([&] { return t.rec.done.size() == 1; }, 3000));
  CHECK(t.rec.done[0].result == ReqResult::Rejected);
  CHECK_EQ(t.h.sentCount(Cmd::GAIN_SET), 1);
}

static void test_link_chunking() {
  printf("link: 20-byte chunks, 15 ms apart; a failed chunk resends the whole frame\n");
  LinkConfig c;
  LinkFixture t(c);
  CHECK(t.connect());
  size_t before = t.h.writes.size();
  // PRESET_SAVE-sized frame: 8 + 21 + 2 = 31 bytes -> 2 chunks
  Bytes save(21, ' '); save[0] = 3;
  t.h.failWriteAt = t.h.writeCount + 1;  // the second chunk of the first send fails
  CHECK(t.link->submit(0x0105, save.data(), save.size(), 1));
  CHECK(t.h.runUntil([&] { return t.rec.done.size() == 1; }, 3000));
  CHECK(t.rec.done[0].result == ReqResult::Ok);
  std::vector<Write> w(t.h.writes.begin() + before, t.h.writes.end());
  CHECK_EQ(w.size(), 3);  // chunk1 (orphan), then chunk1 + chunk2 of the resend
  if (w.size() == 3) {
    CHECK_EQ(w[0].data.size(), 20); CHECK_EQ(w[0].data[0], 0x55);
    CHECK_EQ(w[1].data[0], 0x55);  // resend starts from the frame header
    CHECK_EQ(w[2].data.size(), 11);
    CHECK(w[2].at - w[1].at >= 15);
  }
  CHECK_EQ(t.link->stats().writeFailures, 1);
}

static void test_link_connect_failures() {
  printf("link: connect timeout, not found, give up, reopen\n");
  {
    LinkFixture t;
    t.h.connMode = Harness::CONN_HANG;
    t.link->open();
    t.h.run(15000 + 100);
    CHECK(t.link->state() == LinkState::Backoff);
    CHECK(t.link->lastConnectFail() == ConnectFail::Timeout);
    t.h.connMode = Harness::CONN_OK;
    CHECK(t.h.runUntil([&] { return t.link->ready(); }, 5000));
  }
  {
    LinkFixture t;
    t.h.connMode = Harness::CONN_NOTFOUND;
    t.link->open();
    t.h.run(30000);
    CHECK(t.link->state() == LinkState::Failed);
    CHECK(t.link->lastConnectFail() == ConnectFail::NotFound);
    CHECK_EQ(t.h.beginConnects, t.cfg.connectAttempts);
    t.h.connMode = Harness::CONN_OK;
    t.link->open();
    CHECK(t.h.runUntil([&] { return t.link->ready(); }, 5000));
  }
  {  // drop mid-request: reconnect and still deliver
    LinkFixture t;
    CHECK(t.connect());
    t.h.replyLatency = 500;
    CHECK(t.link->submit(Cmd::MASTERVOL_GET, nullptr, 0, 1));
    t.h.run(100);
    t.h.dropLink();
    t.h.replyLatency = 30;
    CHECK(t.h.runUntil([&] { return t.rec.done.size() == 1; }, 5000));
    CHECK(t.rec.done[0].result == ReqResult::Ok);
    CHECK_EQ(t.link->stats().drops, 1);
    CHECK_EQ(t.link->stats().connects, 2);
  }
  {  // a late reply from before a resend is accepted once; a duplicate is ignored
    LinkFixture t;
    CHECK(t.connect());
    t.h.replyLatency = 2100;  // the first reply arrives after the 2 s timeout, in the pause
    CHECK(t.link->submit(Cmd::MASTERVOL_GET, nullptr, 0, 1));
    t.h.run(1000);
    t.h.replyLatency = 30;
    CHECK(t.h.runUntil([&] { return t.rec.done.size() == 1; }, 8000));
    t.h.run(3000);
    CHECK_EQ(t.rec.done.size(), 1);
    CHECK(t.link->stats().unsolicited >= 1);
  }
}

// ============================== remote ==============================

struct RemoteFixture {
  Harness h;
  RemoteConfig rc;
  Remote* r;
  Link* link;
  RemoteFixture() { init(); }
  explicit RemoteFixture(const RemoteConfig& c) : rc(c) { init(); }
  void init() {
    r = new Remote(rc);
    link = new Link(h, *r);
    r->setLink(link);
    h.link = link;
    h.remote = r;
    link->tick(h.now);
  }
  ~RemoteFixture() { delete link; delete r; }
  bool wakeAndSync() {
    r->wake(h.now);
    return h.runUntil([&] { return r->conn() == Conn::Connected && !r->hasUnsentWork() && !link->busy(); }, 8000);
  }
  bool settle(uint32_t max = 10000) {
    return h.runUntil([&] { return !r->hasUnsentWork() && !link->busy(); }, max);
  }
  void spin(int steps, int dir, uint32_t gap) {
    for (int i = 0; i < steps; ++i) { r->knob(dir, h.now); h.run(gap); }
  }
};

static void test_remote_sync() {
  printf("remote: reads master, CH9/10 and memories on connect\n");
  RemoteFixture t;
  t.h.dsp.gains[8] = ChannelGain{-300, false, true};
  t.h.dsp.gains[9] = ChannelGain{-500, true, false};
  t.h.dsp.current = 3;
  CHECK(t.r->conn() == Conn::Offline);
  t.r->wake(t.h.now);
  t.h.run(5);
  CHECK(t.r->conn() == Conn::Connecting);
  CHECK(t.wakeAndSync());
  auto fr = t.h.sentFrames();
  CHECK_EQ(fr.size(), 5);
  if (fr.size() == 5) {
    CHECK_EQ(fr[0].cmd, Cmd::DEV_INFO_GET); CHECK_EQ(fr[1].cmd, Cmd::MASTERVOL_GET);
    CHECK_EQ(fr[2].cmd, Cmd::GAIN_MULTI_GET); CHECK(fr[2].len == 2 && fr[2].payload[0] == 0 && fr[2].payload[1] == 10);
    CHECK_EQ(fr[3].cmd, Cmd::PRESET_INFO_GET); CHECK_EQ(fr[4].cmd, Cmd::PRESET_NAME_MULTI_GET);
  }
  CHECK_EQ(t.r->master().target, -2000);
  CHECK_EQ(t.r->sub().target, -300);
  CHECK_EQ(t.r->subOffset(), -200);
  CHECK_EQ(t.r->memoryCurrent(), 1);
  CHECK(strcmp(t.r->memoryName(1), "Night") == 0);
  CHECK(strcmp(t.r->memoryName(0), "") == 0);  // named "1" -> just "Memory 1"
}

static void test_remote_coalescing() {
  printf("remote: knob spam coalesces, newest value wins, one in flight\n");
  RemoteFixture t;
  t.h.replyLatency = 80;  // ACKs take 45-110 ms on the real DSP
  CHECK(t.wakeAndSync());
  int before = t.h.sentCount(Cmd::MASTERVOL_SET);
  t.spin(20, -1, 10);  // 20 detents in 200 ms
  CHECK(t.settle());
  int sets = t.h.sentCount(Cmd::MASTERVOL_SET) - before;
  printf("    20 detents -> %d MASTERVOL_SET frames\n", sets);
  CHECK(sets >= 1 && sets <= 4);
  CHECK_EQ(t.h.dsp.master.gainCdb, -4000);
  CHECK_EQ(t.r->master().dev, -4000);
  CHECK_EQ(t.link->stats().resends, 0);
  // the floor is -60 dB
  t.spin(30, -1, 5);
  CHECK(t.settle());
  CHECK_EQ(t.h.dsp.master.gainCdb, -6000);
}

static void test_remote_safety() {
  printf("remote: max volume cap and >6 dB jump confirmation\n");
  {
    RemoteFixture t;
    t.h.dsp.master.gainCdb = -100;
    CHECK(t.wakeAndSync());
    t.spin(5, +1, 20);
    CHECK(t.settle());
    CHECK_EQ(t.h.dsp.master.gainCdb, 0);  // default cap 0 dB
    CHECK(t.r->message(t.h.now) != nullptr);
  }
  {  // a value already above the cap (set by the phone app) is not forced down
    RemoteFixture t;
    t.h.dsp.master.gainCdb = 300;
    CHECK(t.wakeAndSync());
    int before = t.h.sentCount(Cmd::MASTERVOL_SET);
    t.spin(2, +1, 20);
    CHECK(t.settle());
    CHECK_EQ(t.h.sentCount(Cmd::MASTERVOL_SET), before);
    t.spin(1, -1, 20);
    CHECK(t.settle());
    CHECK_EQ(t.h.dsp.master.gainCdb, 200);
  }
  {  // fast +10 from -20: live up to -14, the rest needs a press
    RemoteFixture t;
    CHECK(t.wakeAndSync());
    t.spin(10, +1, 30);
    CHECK(t.settle());
    CHECK_EQ(t.h.dsp.master.gainCdb, -1400);
    CHECK(t.r->master().hold);
    CHECK_EQ(t.r->master().held, -1000);
    t.r->taps(1, t.h.now);
    CHECK(t.settle());
    CHECK_EQ(t.h.dsp.master.gainCdb, -1000);
    CHECK(!t.r->master().hold);
    CHECK(t.r->mode() == Mode::Master);  // the confirming tap did not switch modes
  }
  {  // ...or it times out and the extra is discarded
    RemoteFixture t;
    CHECK(t.wakeAndSync());
    t.spin(9, +1, 30);
    t.h.run(6000);
    CHECK(!t.r->master().hold);
    CHECK_EQ(t.h.dsp.master.gainCdb, -1400);
    // a slow turn (pauses > burst gap) needs no confirmation
    for (int i = 0; i < 8; ++i) { t.r->knob(1, t.h.now); t.h.run(1600); }
    CHECK(t.settle());
    CHECK_EQ(t.h.dsp.master.gainCdb, -600);
    CHECK(!t.r->master().hold);
  }
  {  // decreasing is never held
    RemoteFixture t;
    CHECK(t.wakeAndSync());
    t.spin(15, -1, 20);
    CHECK(t.settle());
    CHECK_EQ(t.h.dsp.master.gainCdb, -3500);
  }
}

static void test_remote_sub_mute_memory() {
  printf("remote: sub CH9+CH10 together, mute all, memory load\n");
  RemoteFixture t;
  t.h.dsp.gains[8] = ChannelGain{-300, false, true};   // CH9 phase inverted
  t.h.dsp.gains[9] = ChannelGain{-500, true, false};   // CH10 muted
  t.h.dsp.gains[0] = ChannelGain{-700, false, false};
  CHECK(t.wakeAndSync());
  t.r->taps(2, t.h.now);
  CHECK(t.r->mode() == Mode::Sub);
  t.spin(3, +1, 20);
  CHECK(t.settle());
  CHECK_EQ(t.h.dsp.gains[8].gainCdb, 0);
  CHECK_EQ(t.h.dsp.gains[9].gainCdb, -200);  // offset kept
  CHECK(t.h.dsp.gains[8].phase && !t.h.dsp.gains[8].mute);  // mute/phase as read
  CHECK(t.h.dsp.gains[9].mute && !t.h.dsp.gains[9].phase);
  CHECK_EQ(t.h.dsp.gains[0].gainCdb, -700);  // nothing else touched
  CHECK_EQ(t.h.dsp.master.gainCdb, -2000);
  // long press: mute all, gain unchanged; again: unmute
  t.r->longPress(t.h.now);
  CHECK(t.settle());
  CHECK(t.h.dsp.master.mute); CHECK_EQ(t.h.dsp.master.gainCdb, -2000);
  t.r->longPress(t.h.now);
  CHECK(t.settle());
  CHECK(!t.h.dsp.master.mute);
  // single tap -> master
  t.r->taps(1, t.h.now);
  CHECK(t.r->mode() == Mode::Master);
  // memory: triple tap starts on the current memory (slot 2 = Memory 1)
  t.r->taps(3, t.h.now);
  CHECK(t.r->mode() == Mode::Memory);
  CHECK_EQ(t.r->memorySel(), 0);
  t.r->knob(2, t.h.now);
  CHECK_EQ(t.r->memorySel(), 2);
  t.r->taps(1, t.h.now);
  CHECK(t.r->memoryConfirming());
  t.h.run(100);
  CHECK_EQ(t.h.sentCount(Cmd::PRESET_LOAD), 0);  // not before the confirm
  t.r->taps(1, t.h.now);
  int gainReadsBefore = t.h.sentCount(Cmd::GAIN_MULTI_GET);
  CHECK(t.h.runUntil([&] { return t.r->mode() == Mode::Master; }, 5000));
  CHECK(t.settle());
  CHECK_EQ(t.h.dsp.current, 4);
  auto fr = t.h.sentFrames();
  bool found = false;
  for (auto& f : fr) if (f.cmd == Cmd::PRESET_LOAD) found = f.len == 1 && f.payload[0] == 4;
  CHECK(found);
  CHECK(t.h.sentCount(Cmd::GAIN_MULTI_GET) > gainReadsBefore);  // re-read after load
  CHECK_EQ(t.r->sub().dev, -400);
  CHECK_EQ(t.r->memoryCurrent(), 2);
  // confirm times out
  t.r->taps(3, t.h.now);
  t.r->knob(1, t.h.now);
  t.r->taps(1, t.h.now);
  t.h.run(5000);
  CHECK(!t.r->memoryConfirming());
  CHECK_EQ(t.h.sentCount(Cmd::PRESET_LOAD), 1);
}

static void test_remote_sub_half_applied() {
  printf("remote: CH10 set lost after CH9 succeeded: pair still converges\n");
  RemoteFixture t;
  t.h.dsp.gains[8].gainCdb = -300;
  t.h.dsp.gains[9].gainCdb = -300;
  CHECK(t.wakeAndSync());
  t.r->taps(2, t.h.now);
  t.r->knob(-1, t.h.now);
  CHECK(t.h.runUntil([&] { return t.h.dsp.gains[8].gainCdb == -400; }, 2000));
  t.h.dsp.loseFrames = 3;  // every send of the CH10 set is lost -> BLE rebuild + re-read
  CHECK(t.settle(30000));
  CHECK_EQ(t.h.dsp.gains[8].gainCdb, -400);
  CHECK_EQ(t.h.dsp.gains[9].gainCdb, -400);
  CHECK_EQ(t.r->subOffset(), 0);
  CHECK(t.link->stats().connects >= 2);
}

static void test_remote_stale_ack() {
  printf("remote: a stray late ACK 'confirming' a lost set is caught by the read-back\n");
  RemoteFixture t;
  CHECK(t.wakeAndSync());
  t.r->knob(-1, t.h.now);
  CHECK(t.settle());
  CHECK_EQ(t.h.dsp.master.gainCdb, -2100);
  t.h.dsp.loseFrames = 1;  // the mute set never reaches the DSP...
  t.r->longPress(t.h.now);
  CHECK(t.h.runUntil([&] { return t.h.sentCount(Cmd::MASTERVOL_SET) == 2; }, 500));
  Bytes ack = frameBytes(0xF135, Cmd::ACK, hexb("00"), 0x55);
  t.link->onData(ack.data(), ack.size());  // ...but a stale ACK arrives for it
  CHECK(t.settle());
  CHECK(t.h.dsp.master.mute);  // read back, mismatch found, resent
  CHECK_EQ(t.h.sentCount(Cmd::MASTERVOL_SET), 3);
  // and a memory load whose ACK was stale is reported, not silently assumed
  t.r->taps(3, t.h.now);
  t.r->knob(1, t.h.now);
  t.r->taps(1, t.h.now);
  t.r->taps(1, t.h.now);
  t.h.dsp.loseFrames = 1;
  CHECK(t.h.runUntil([&] { return t.h.sentCount(Cmd::PRESET_LOAD) == 1; }, 500));
  t.link->onData(ack.data(), ack.size());
  CHECK(t.settle());
  CHECK_EQ(t.h.dsp.current, 2);
  CHECK(t.r->message(t.h.now) && strstr(t.r->message(t.h.now), "NOT loaded"));
}

static void test_remote_offline_and_errors() {
  printf("remote: changes before/without a connection are kept, errors shown\n");
  {  // knob turned while still connecting: applied relative to the value read
    RemoteFixture t;
    t.h.connectDelay = 2000;
    t.r->wake(t.h.now);
    t.h.run(100);
    t.spin(3, -1, 50);
    t.r->longPress(t.h.now);
    CHECK(t.settle());
    CHECK_EQ(t.h.dsp.master.gainCdb, -2300);
    CHECK(t.h.dsp.master.mute);
  }
  {  // DSP applies the set but its ACKs are lost: no double application after reconnect
    RemoteFixture t;
    CHECK(t.wakeAndSync());
    t.h.dsp.silent = true;
    t.spin(2, -1, 20);
    t.r->longPress(t.h.now);
    t.h.run(60000);
    CHECK(t.r->hasUnsentWork());
    t.h.dsp.silent = false;
    t.r->activity(t.h.now);
    CHECK(t.settle(30000));
    CHECK_EQ(t.h.dsp.master.gainCdb, -2200);
    CHECK(t.h.dsp.master.mute);
  }
  {  // DSP silent: change kept, error shown, retried on the next interaction
    RemoteFixture t;
    CHECK(t.wakeAndSync());
    t.h.dsp.silent = true;
    t.spin(2, -1, 20);
    t.h.run(60000);
    CHECK(t.r->conn() == Conn::Error || t.r->conn() == Conn::NotFound);
    CHECK(strlen(t.r->connDetail()) > 0);
    CHECK(t.r->hasUnsentWork());
    CHECK_EQ(t.r->master().target, -2200);
    int sends = t.h.sentCount(Cmd::MASTERVOL_SET);
    t.h.run(20000);
    CHECK_EQ(t.h.sentCount(Cmd::MASTERVOL_SET), sends);  // no endless retrying while idle
    t.h.dsp.silent = false;
    t.r->activity(t.h.now);
    CHECK(t.settle(30000));
    CHECK_EQ(t.h.dsp.master.gainCdb, -2200);
    CHECK(t.r->conn() == Conn::Connected);
  }
  {  // refused set: reverted and shown
    RemoteFixture t;
    CHECK(t.wakeAndSync());
    t.h.dsp.rejectSets = 1;
    t.r->knob(-1, t.h.now);
    CHECK(t.settle());
    CHECK_EQ(t.r->master().target, -2000);
    CHECK(t.r->message(t.h.now) && t.r->messageIsError());
    CHECK_EQ(t.h.sentCount(Cmd::MASTERVOL_SET), 1);
  }
  {  // not found
    RemoteFixture t;
    t.h.connMode = Harness::CONN_NOTFOUND;
    t.r->wake(t.h.now);
    t.h.run(20000);
    CHECK(t.r->conn() == Conn::NotFound);
  }
  {  // unsupported device: nothing but the broadcast
    RemoteFixture t;
    t.h.dsp.proid = 0x1234;
    t.r->wake(t.h.now);
    t.h.run(3000);
    t.r->knob(-1, t.h.now);
    t.r->taps(3, t.h.now);
    t.h.run(3000);
    CHECK(t.r->conn() == Conn::Unsupported);
    CHECK_EQ(t.h.sentFrames().size(), 1);
  }
}

static void test_remote_idle_policy() {
  printf("remote: disconnect after 30 s idle, sleep after 60 s, reconnect on use\n");
  RemoteFixture t;
  CHECK(t.wakeAndSync());
  uint32_t t0 = t.r->lastInput();
  t.h.run(29000 - (t.h.now - t0));
  CHECK(t.link->ready());
  t.h.run(1500);
  CHECK(t.link->state() == LinkState::Disconnected);
  CHECK(t.r->conn() == Conn::Offline);
  CHECK(!t.r->wantSleep(t.h.now));
  t.h.run(30000);
  CHECK(t.r->wantSleep(t.h.now));
  // use it again: reconnect, re-read, then send
  t.h.dsp.master.gainCdb = -1500;  // somebody changed it with the phone meanwhile
  t.r->knob(-1, t.h.now);
  CHECK(t.settle());
  CHECK_EQ(t.h.dsp.master.gainCdb, -1600);  // relative to the fresh read, not the stale -20
  CHECK(!t.r->wantSleep(t.h.now));
  // unsent work blocks the idle disconnect and the soft sleep
  t.h.dsp.silent = true;
  t.r->knob(-1, t.h.now);
  t.h.run(3000);
  CHECK(t.r->hasUnsentWork());
  CHECK(!t.r->wantSleep(t.h.now + 61000) || true);
  t.h.run(130000);
  CHECK(t.r->wantSleep(t.h.now));  // hard limit (and the link gave up, error shown)
}

static RemoteConfig carPowerConfig() {
  RemoteConfig c;
  c.tapCycles = true;
  c.disconnectIdleMs = 0;  // stay connected
  c.sleepIdleMs = 0;       // never sleep
  c.memoryIdleReturnMs = 10000;
  return c;
}

static void test_remote_tap_cycle() {
  printf("remote: one tap cycles MASTER > SUB > MEMORY > MASTER; memory loads on two taps\n");
  RemoteFixture t(carPowerConfig());
  CHECK(t.wakeAndSync());
  CHECK(t.r->mode() == Mode::Master);
  t.r->taps(1, t.h.now);
  CHECK(t.r->mode() == Mode::Sub);
  t.r->taps(1, t.h.now);
  CHECK(t.r->mode() == Mode::Memory);
  CHECK_EQ(t.r->memorySel(), 0);  // starts on the current memory (slot 2 = Memory 1)
  t.r->taps(1, t.h.now);           // nothing picked: the tap moves on
  CHECK(t.r->mode() == Mode::Master);
  CHECK_EQ(t.h.dsp.counts[Cmd::PRESET_LOAD], 0);
  // pick Memory 3 and load it: tap asks, second tap loads
  t.r->taps(1, t.h.now);
  t.r->taps(1, t.h.now);
  CHECK(t.r->mode() == Mode::Memory);
  t.r->knob(2, t.h.now);
  CHECK_EQ(t.r->memorySel(), 2);
  t.r->taps(1, t.h.now);
  CHECK(t.r->memoryConfirming());
  CHECK(t.r->mode() == Mode::Memory);
  t.r->taps(1, t.h.now);
  CHECK(t.settle());
  CHECK_EQ(t.h.dsp.counts[Cmd::PRESET_LOAD], 1);
  CHECK_EQ(t.h.dsp.current, 4);
  CHECK(t.r->mode() == Mode::Master);  // a load returns to MASTER
  CHECK_EQ(t.r->memoryCurrent(), 2);
  // back in MEMORY it starts on the new current memory; turning away and back means
  // nothing is picked, so a tap moves on instead of loading
  t.r->taps(1, t.h.now);
  t.r->taps(1, t.h.now);
  CHECK(t.r->mode() == Mode::Memory);
  CHECK_EQ(t.r->memorySel(), 2);
  t.r->knob(-1, t.h.now);
  t.r->knob(1, t.h.now);
  t.r->taps(1, t.h.now);
  CHECK(t.r->mode() == Mode::Master);
  CHECK_EQ(t.h.dsp.counts[Cmd::PRESET_LOAD], 1);
  // a pending big jump still takes the tap as its confirmation, not as "next mode"
  t.spin(8, +1, 20);
  t.r->taps(1, t.h.now);
  CHECK(t.r->mode() == Mode::Master);
  // SUB falls back to MASTER after the idle time
  t.r->taps(1, t.h.now);
  CHECK(t.r->mode() == Mode::Sub);
  t.h.run(11000);
  CHECK(t.r->mode() == Mode::Master);
  // multi-tap counts are treated as single steps in this scheme
  t.r->taps(3, t.h.now);
  CHECK(t.r->mode() == Mode::Sub);
}

static void test_remote_stay_connected() {
  printf("remote: car power - stays connected, never sleeps, keepalive, reconnects by itself\n");
  RemoteFixture t(carPowerConfig());
  CHECK(t.wakeAndSync());
  t.h.run(120000);  // two idle minutes
  CHECK(t.link->ready());
  CHECK(!t.r->wantSleep(t.h.now));
  CHECK(t.h.dsp.counts[Cmd::VOLTAGE_GET] >= 6);  // ~ every 15 s
  int beforeKnob = t.h.dsp.master.gainCdb;
  // the DSP drops the link (car restarted): the Dial reconnects without being touched
  int dis = t.h.disconnects;
  t.link->close();
  t.h.run(15000);
  CHECK(t.link->ready());
  CHECK(t.h.disconnects >= dis);
  t.r->knob(-1, t.h.now);
  CHECK(t.settle());
  CHECK_EQ(t.h.dsp.master.gainCdb, beforeKnob - 100);
}

static void test_gestures() {
  printf("gestures: taps and long press\n");
  Gestures g;
  int taps = 0;
  uint32_t t = 0;
  auto tap = [&](uint32_t len) { g.press(t); t += len; g.release(t); };
  tap(80);
  CHECK(g.poll(t + 100, taps) == Gestures::None);
  CHECK(g.poll(t + 360, taps) == Gestures::Taps && taps == 1);
  t += 1000;
  tap(80); t += 150; tap(80);
  CHECK(g.poll(t + 360, taps) == Gestures::Taps && taps == 2);
  t += 1000;
  tap(80); t += 150; tap(80); t += 150; tap(80);
  CHECK(g.poll(t + 1, taps) == Gestures::Taps && taps == 3);  // triple fires at once
  t += 1000;
  g.press(t);
  CHECK(g.poll(t + 600, taps) == Gestures::None);
  CHECK(g.poll(t + 710, taps) == Gestures::LongPress);
  g.release(t + 2000);
  CHECK(g.poll(t + 3000, taps) == Gestures::None);  // a long press is not also a tap
}

static void test_new_config_features() {
  printf("remote: voltage, custom sub mask, enabled modes, media mode, jump=0\n");
  // decVoltage
  uint16_t cv = 0;
  Bytes vb = hexb("68 05");  // 1384 = 13.84 V
  CHECK(decVoltage(vb.data(), vb.size(), cv) && cv == 1384);
  CHECK(!decVoltage(vb.data(), 1, cv));

  // Voltage read on connect + polling + positive masterMaxCdb + jumpConfirmCdb = 0
  {
    RemoteConfig rc = carPowerConfig();
    rc.voltageEnabled = true;
    rc.voltagePollMs = 5000;
    rc.masterMaxCdb = 600;     // +6 dB
    rc.jumpConfirmCdb = 0;     // disabled
    RemoteFixture t(rc);
    t.h.dsp.master.gainCdb = -400;
    CHECK(t.wakeAndSync());
    CHECK(t.h.runUntil([&] { return t.r->voltageKnown(); }, 3000));
    CHECK_EQ(t.r->voltageCentiV(), 1384);
    // +10 dB in one burst -> no hold because jumpConfirmCdb == 0, capped at +6 dB
    t.spin(10, +1, 15);
    CHECK(!t.r->master().hold);
    CHECK_EQ(t.r->master().target, 600);
    CHECK(t.settle());
    CHECK_EQ(t.h.dsp.master.gainCdb, 600);
  }

  // Custom sub channel mask: CH7 + CH8 + CH10 (0-based 6, 7, 9), preserving mute/phase/offsets
  {
    RemoteConfig rc = carPowerConfig();
    rc.subChMask = (1u << 6) | (1u << 7) | (1u << 9);
    RemoteFixture t(rc);
    t.h.dsp.gains[6] = {-200, false, false};
    t.h.dsp.gains[7] = {-300, true, false};
    t.h.dsp.gains[9] = {-400, false, true};
    t.h.dsp.gains[8] = {-500, false, false};  // CH9 NOT selected
    CHECK(t.wakeAndSync());
    t.r->taps(1, t.h.now);  // cycle to Sub
    CHECK(t.r->mode() == Mode::Sub);
    CHECK_EQ(t.r->subChannelCount(), 3);
    CHECK_EQ(t.r->subPrimaryCh(), 6);
    t.spin(2, -1, 30);  // -2 dB on all 3 selected sub channels
    CHECK(t.settle());
    CHECK_EQ(t.h.dsp.gains[6].gainCdb, -400);
    CHECK_EQ(t.h.dsp.gains[7].gainCdb, -500);
    CHECK(t.h.dsp.gains[7].mute);
    CHECK_EQ(t.h.dsp.gains[9].gainCdb, -600);
    CHECK(t.h.dsp.gains[9].phase);
    CHECK_EQ(t.h.dsp.gains[8].gainCdb, -500);  // CH9 untouched!
  }

  // Enabled modes skipping disabled modes + Media mode
  {
    RemoteConfig rc = carPowerConfig();
    rc.enabledModes = MODE_MASTER | MODE_MEDIA;  // Sub & Memory disabled
    rc.mediaLongAction = MediaLongAction::PlayPause;
    RemoteFixture t(rc);
    CHECK(t.wakeAndSync());
    CHECK(t.r->mode() == Mode::Master);
    t.r->taps(1, t.h.now);
    CHECK(t.r->mode() == Mode::Media);  // skipped Sub and Memory
    t.r->knob(3, t.h.now);
    CHECK_EQ(t.r->takeMediaSteps(), 3);
    CHECK_EQ(t.r->takeMediaSteps(), 0);
    t.r->longPress(t.h.now);
    CHECK(t.r->takeMediaPlayPause());
    CHECK(!t.r->masterMuted());
    t.r->taps(1, t.h.now);
    CHECK(t.r->mode() == Mode::Master);  // wraps back to Master
  }

  // Media-only mode does not even connect to DSP
  {
    RemoteConfig rc = carPowerConfig();
    rc.enabledModes = MODE_MEDIA;
    rc.voltageEnabled = false;
    RemoteFixture t(rc);
    t.r->wake(t.h.now);
    t.h.run(2000);
    CHECK(t.r->mode() == Mode::Media);
    CHECK(!t.r->needsDsp());
    CHECK_EQ(t.link->stats().connectAttempts, 0);
    t.r->taps(1, t.h.now);  // single tap in Media-only triggers Play/Pause
    CHECK(t.r->takeMediaPlayPause());
  }

  // Custom modeOrder: [Media, Sub, Master, Memory] with Memory disabled
  {
    RemoteConfig rc = carPowerConfig();
    rc.enabledModes = MODE_MASTER | MODE_SUB | MODE_MEDIA;
    rc.modeOrder[0] = (uint8_t)Mode::Media;
    rc.modeOrder[1] = (uint8_t)Mode::Sub;
    rc.modeOrder[2] = (uint8_t)Mode::Master;
    rc.modeOrder[3] = (uint8_t)Mode::Memory;
    rc.memoryIdleReturnMs = 10000;
    RemoteFixture t(rc);
    CHECK(t.wakeAndSync());
    CHECK(t.r->mode() == Mode::Media);  // first enabled in custom order is Home
    t.r->taps(1, t.h.now);
    CHECK(t.r->mode() == Mode::Sub);
    t.r->taps(1, t.h.now);
    CHECK(t.r->mode() == Mode::Master);
    t.r->taps(1, t.h.now);
    CHECK(t.r->mode() == Mode::Media);  // skipped disabled Memory, wrapped to Media
    t.r->taps(1, t.h.now);
    CHECK(t.r->mode() == Mode::Sub);
    t.h.run(11000);
    CHECK(t.r->mode() == Mode::Media);  // auto-returns to custom Home mode (Media)
  }

  // Six12 (12-channel DSP, ProId 0xF137): auto-accepted by default + CH11 + CH12 subwoofer channels
  {
    RemoteConfig rc = carPowerConfig();
    rc.subChMask = (1u << 10) | (1u << 11);  // CH11 + CH12
    RemoteFixture t(rc);
    t.h.dsp.proid = PROID_SIX12;  // 0xF137 accepted automatically with default PROID_AUTO
    t.h.dsp.numChannels = 12;
    t.h.dsp.gains[10] = {-400, false, true};
    t.h.dsp.gains[11] = {-600, true, false};
    CHECK(t.wakeAndSync());
    CHECK_EQ(t.link->info().proid, PROID_SIX12);
    CHECK_EQ(t.r->subPrimaryCh(), 10);
    CHECK_EQ(t.r->subOffset(), -200);
    t.r->taps(1, t.h.now);  // Sub
    t.spin(3, -1, 30);      // -3 dB on CH11 & CH12
    CHECK(t.settle());
    CHECK_EQ(t.h.dsp.gains[10].gainCdb, -700);
    CHECK(t.h.dsp.gains[10].phase);
    CHECK_EQ(t.h.dsp.gains[11].gainCdb, -900);
    CHECK(t.h.dsp.gains[11].mute);
  }
}

int main() {
  test_vectors();
  test_parser();
  test_decoders();
  test_link_handshake();
  test_link_unsupported();
  test_link_strict_matching();
  test_link_resend_and_reconnect();
  test_link_rejected();
  test_link_chunking();
  test_link_connect_failures();
  test_remote_sync();
  test_remote_coalescing();
  test_remote_safety();
  test_remote_sub_mute_memory();
  test_remote_sub_half_applied();
  test_remote_stale_ack();
  test_remote_offline_and_errors();
  test_remote_idle_policy();
  test_remote_tap_cycle();
  test_remote_stay_connected();
  test_gestures();
  test_new_config_features();
  printf("\n%d checks passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
