// Drives the firmware's C++ Link + Remote, in real time, against sixten-tool's Python
// SimDsp (with fault injection) through sim_bridge.py over TCP. Started by sim_bridge.py:
//   sim_client.exe <port> <connect_timeout_ms>
// Line protocol (one command per line):
//   to bridge:   CONNECT <session> | WRITE <hex> | DISCONNECT | RESULT <json>
//   from bridge: C <session> | F <session> <msg> | N <hex> | X <session>
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <ws2tcpip.h>
#pragma comment(lib, "winmm.lib")
#include <mmsystem.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "sixten_link.h"
#include "sixten_remote.h"

using namespace sixten;

static uint32_t nowMs() {
  using namespace std::chrono;
  static auto t0 = steady_clock::now();
  return (uint32_t)duration_cast<milliseconds>(steady_clock::now() - t0).count() + 1;
}

class TcpTransport : public Transport {
 public:
  SOCKET s = INVALID_SOCKET;
  Link* link = nullptr;
  uint32_t session = 0;
  bool connected = false;
  std::string rx;

  void sendLine(const std::string& l) {
    std::string m = l + "\n";
    ::send(s, m.data(), (int)m.size(), 0);
  }
  void beginConnect(uint32_t sess) override {
    session = sess;
    connected = false;
    sendLine("CONNECT " + std::to_string(sess));
  }
  bool write(const uint8_t* d, size_t n) override {
    if (!connected) return false;
    static const char* hx = "0123456789abcdef";
    std::string h = "WRITE ";
    for (size_t i = 0; i < n; ++i) { h += hx[d[i] >> 4]; h += hx[d[i] & 15]; }
    sendLine(h);
    return true;
  }
  void disconnect() override {
    connected = false;
    session = 0;
    sendLine("DISCONNECT");
  }
  void poll() {
    for (;;) {
      fd_set fs;
      FD_ZERO(&fs);
      FD_SET(s, &fs);
      timeval tv{0, 0};
      if (select(0, &fs, nullptr, nullptr, &tv) <= 0) break;
      char buf[4096];
      int n = recv(s, buf, sizeof buf, 0);
      if (n <= 0) { fprintf(stderr, "bridge closed\n"); exit(3); }
      rx.append(buf, n);
    }
    size_t p;
    while ((p = rx.find('\n')) != std::string::npos) {
      std::string line = rx.substr(0, p);
      rx.erase(0, p + 1);
      handle(line);
    }
  }
  void handle(const std::string& line) {
    if (line.empty()) return;
    char kind = line[0];
    const char* arg = line.c_str() + 2;
    if (kind == 'C') {
      uint32_t ss = (uint32_t)strtoul(arg, nullptr, 10);
      if (ss == session) { connected = true; link->onConnected(ss); }
    } else if (kind == 'F') {
      uint32_t ss = (uint32_t)strtoul(arg, nullptr, 10);
      if (ss == session) link->onConnectFailed(ss, ConnectFail::Error);
    } else if (kind == 'X') {
      uint32_t ss = (uint32_t)strtoul(arg, nullptr, 10);
      if (ss == session && connected) { connected = false; link->onDisconnected(ss); }
    } else if (kind == 'N') {
      if (!connected) return;
      uint8_t b[600];
      size_t n = 0;
      for (const char* q = arg; q[0] && q[1] && n < sizeof b; q += 2) {
        unsigned v;
        sscanf(q, "%2x", &v);
        b[n++] = (uint8_t)v;
      }
      link->onData(b, n);
    }
  }
};

static TcpTransport T;
static Remote* R;
static Link* L;
static int userRetries = 0;

static void step() {
  T.poll();
  uint32_t n = nowMs();
  L->tick(n);
  R->tick(n);
  Sleep(1);
}

static void run(uint32_t ms) {
  uint32_t end = nowMs() + ms;
  while ((int32_t)(nowMs() - end) < 0) step();
}

// Waits until everything the user asked for is confirmed. When the remote has given up
// (error shown), behave like the user: touch it again, which re-arms the retries.
static bool settle(uint32_t maxMs = 120000) {
  uint32_t end = nowMs() + maxMs;
  uint32_t lastPoke = 0;
  while ((int32_t)(nowMs() - end) < 0) {
    Conn c = R->conn();
    bool synced = c == Conn::Connected;
    if (synced && !R->hasUnsentWork() && !L->busy()) return true;
    if ((c == Conn::Error || c == Conn::NotFound || c == Conn::Offline) &&
        (uint32_t)(nowMs() - lastPoke) > 1000) {
      R->activity(nowMs());
      lastPoke = nowMs();
      ++userRetries;
    }
    step();
  }
  return false;
}

static void spin(int steps, int dir, uint32_t gap) {
  for (int i = 0; i < steps; ++i) {
    R->knob(dir, nowMs());
    run(gap);
  }
}

static int fails = 0;
#define EXPECT(c) do { if (!(c)) { ++fails; fprintf(stderr, "EXPECT failed line %d: %s\n", __LINE__, #c); } } while (0)

int main(int argc, char** argv) {
  if (argc < 3) return 2;
  timeBeginPeriod(1);
  WSADATA w;
  WSAStartup(MAKEWORD(2, 2), &w);
  T.s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons((u_short)atoi(argv[1]));
  inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
  if (connect(T.s, (sockaddr*)&a, sizeof a) != 0) return 2;
  int one = 1;
  setsockopt(T.s, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof one);

  LinkConfig lc;
  lc.connectTimeoutMs = (uint32_t)atoi(argv[2]);
  lc.connectAttempts = 6;
  RemoteConfig rc;
  rc.disconnectIdleMs = 4000;  // shortened so the idle path is exercised quickly
  rc.sleepIdleMs = 8000;
  rc.sleepHardMs = 300000;
  Remote remote(rc);
  Link link(T, remote, lc);
  remote.setLink(&link);
  T.link = &link;
  R = &remote;
  L = &link;
  link.tick(nowMs());

  // 1. wake: connect, handshake, read master / CH9-10 / memories
  remote.wake(nowMs());
  EXPECT(settle());
  int16_t m0 = remote.master().dev;

  // 2. master: fast spin down 15 dB (coalesced)
  spin(15, -1, 15);
  EXPECT(settle());
  EXPECT(remote.master().dev == m0 - 1500);

  // 3. mute all
  remote.longPress(nowMs());
  EXPECT(settle());

  // 4. memory 2 (slot 3): triple tap, knob, tap, tap. A failed load is shown and dropped,
  //    so the "user" tries again.
  for (int i = 0; i < 6 && remote.memoryCurrent() != 1; ++i) {
    remote.taps(3, nowMs());
    run(50);
    remote.knob(1 - remote.memorySel(), nowMs());
    run(50);
    remote.taps(1, nowMs());
    run(300);
    remote.taps(1, nowMs());
    uint32_t end = nowMs() + 60000;
    while (remote.memoryLoading() && (int32_t)(nowMs() - end) < 0) step();
    settle();
    if (remote.memoryCurrent() != 1) ++userRetries;
  }
  EXPECT(remote.memoryCurrent() == 1);

  // 5. sub: double tap, -6 dB slowly (CH9 and CH10 together)
  remote.taps(2, nowMs());
  int16_t s0 = remote.sub().dev;
  spin(6, -1, 120);
  EXPECT(settle());
  EXPECT(remote.sub().dev == s0 - 600);

  // 6. master: +10 dB in one burst -> held at +6, confirmed by a tap
  remote.taps(1, nowMs());
  run(400);
  spin(10, +1, 15);
  bool held = remote.master().hold;
  remote.taps(1, nowMs());
  EXPECT(settle());
  EXPECT(held);
  EXPECT(remote.master().dev == m0 - 500);

  // 7. idle: link drops after disconnectIdle, sleep wanted after sleepIdle
  uint32_t idleStart = nowMs();
  while (link.active() && nowMs() - idleStart < 20000) step();
  EXPECT(!link.active());
  while (!remote.wantSleep(nowMs()) && nowMs() - idleStart < 30000) step();
  EXPECT(remote.wantSleep(nowMs()));

  // 8. wake again: reconnect, re-read, one more change
  remote.wake(nowMs());
  EXPECT(settle());
  remote.knob(-1, nowMs());
  EXPECT(settle());
  EXPECT(remote.master().dev == m0 - 600);

  const LinkStats& st = link.stats();
  char res[600];
  snprintf(res, sizeof res,
           "RESULT {\"master\": %d, \"muted\": %s, \"sub\": %d, \"memory_slot\": %d, \"fails\": %d, "
           "\"user_retries\": %d, \"connects\": %u, \"connect_attempts\": %u, \"drops\": %u, "
           "\"timeouts\": %u, \"resends\": %u, \"write_failures\": %u, \"unsolicited\": %u, "
           "\"commands\": %u, \"frames_sent\": %u, \"bad_checksums\": %u}",
           remote.master().dev, remote.masterMuted() ? "true" : "false", remote.sub().dev,
           remote.memoryCurrent() + FIRST_MEMORY_SLOT, fails, userRetries, st.connects,
           st.connectAttempts, st.drops, st.timeouts, st.resends, st.writeFailures, st.unsolicited,
           st.commands, st.framesSent, link.parser().badChecksums);
  T.sendLine(res);
  run(200);
  closesocket(T.s);
  return fails ? 1 : 0;
}
