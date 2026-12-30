// SixTen DSP wire protocol: framing, checksum, stream parser, encoders, decoders.
// Plain C++ (no Arduino / NimBLE), ported from sixten-tool/sixten/protocol.py + model.py.
// See PROTOCOL.md sections 2, 4 and 7.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace sixten {

constexpr uint8_t SYNC = 0x55;
constexpr uint8_t HOST_B1 = 0xFF;
constexpr uint16_t BROADCAST = 0xFFFF;
constexpr uint16_t PROID_SIXTEN = 0xF135;
constexpr uint16_t PROID_SIX12 = 0xF137;
constexpr uint16_t PROID_AUTO = 0xFFFF;  // accept both SixTen (0xF135) and Six Twelve (0xF137)
inline bool isKnownProid(uint16_t id) { return id == PROID_SIXTEN || id == PROID_SIX12; }
constexpr size_t HEADER_LEN = 8;
constexpr size_t MAX_PAYLOAD = 600;  // largest real reply is 252 bytes; anything bigger is garbage
constexpr size_t MAX_FRAME = HEADER_LEN + MAX_PAYLOAD + 2;

constexpr int16_t GAIN_MIN_CDB = -6000;  // -60 dB (centi-dB = dB x 100, the wire unit)
constexpr int16_t GAIN_MAX_CDB = 600;    // +6 dB
constexpr uint8_t PST_LIVE = 0;
constexpr uint8_t NUM_OUTPUTS = 10;  // SixTen has 10 outputs
constexpr uint8_t MAX_OUTPUTS = 12;  // Six12 has 12 outputs (CH1..CH12)
constexpr uint8_t FIRST_MEMORY_SLOT = 2;  // memories are slots 2..7, shown as Memory 1..6
constexpr uint8_t NUM_MEMORIES = 6;

namespace Cmd {
constexpr uint16_t ACK = 0x0001;
constexpr uint16_t DEV_INFO_GET = 0x0003;
constexpr uint16_t PRESET_INFO_GET = 0x0101;
constexpr uint16_t PRESET_NAME_MULTI_GET = 0x0104;
constexpr uint16_t PRESET_LOAD = 0x0106;
constexpr uint16_t GAIN_MULTI_GET = 0x0202;
constexpr uint16_t GAIN_SET = 0x0301;
constexpr uint16_t MASTERVOL_GET = 0x1001;
constexpr uint16_t MASTERVOL_SET = 0x1101;
constexpr uint16_t VOLTAGE_GET = 0x2001;
}  // namespace Cmd

const char* cmdName(uint16_t cmd);
// True for commands answered by ACK (0x0001) rather than by the same cmd.
bool isSetCmd(uint16_t cmd);
uint16_t expectedReply(uint16_t cmd);
// Multi get/set and preset load get the long timeout.
bool isMulti(uint16_t cmd);

uint16_t checksum(const uint8_t* payload, size_t n);

// Encodes a host frame into out (capacity cap). Returns the length, or 0 if it does not fit.
size_t encodeFrame(uint16_t addr, uint16_t cmd, const uint8_t* payload, size_t n, uint8_t* out,
                   size_t cap, uint8_t b1 = HOST_B1);

struct Frame {
  uint8_t b1 = 0;
  uint16_t addr = 0;
  uint16_t cmd = 0;
  uint16_t len = 0;
  uint8_t payload[MAX_PAYLOAD];
};

// Byte-stream reassembler (PROTOCOL.md 6.4 item 7). Keeps bytes after a frame, resyncs
// from the byte after a bad 0x55, caps the length, verifies the checksum, and skips the
// zero padding the DSP puts in its last 20-byte notification.
class FrameParser {
 public:
  void reset() { n_ = 0; }
  // Appends data. Call next() until it returns false to drain complete frames.
  void feed(const uint8_t* data, size_t len);
  bool next(Frame& out);
  uint32_t dropped = 0;        // bytes discarded while resyncing
  uint32_t badChecksums = 0;

 private:
  void consume(size_t k);
  uint8_t buf_[MAX_FRAME * 2];
  size_t n_ = 0;
};

// ---- payload encoders -------------------------------------------------------------------
// Each writes into out and returns the payload length.
size_t encMasterSet(int16_t gainCdb, bool mute, bool phase, uint8_t out[4]);
size_t encGainSet(uint8_t ch, int16_t gainCdb, bool mute, bool phase, uint8_t out[6]);
size_t encGainMultiGet(uint8_t count, uint8_t out[2]);  // pst 0, count
size_t encPresetLoad(uint8_t slot, uint8_t out[1]);

// ---- reply decoders (bounds-checked; return false on a malformed reply) ---------------
struct DeviceInfo {
  uint16_t proid = 0;
  uint8_t addr = 0;
  uint8_t fw[3] = {0, 0, 0};
  uint8_t date[3] = {0, 0, 0};  // yy, mm, dd
};
bool decDeviceInfo(const uint8_t* p, size_t n, DeviceInfo& out);

struct ChannelGain {
  int16_t gainCdb = 0;
  bool mute = false;
  bool phase = false;
};
bool decMaster(const uint8_t* p, size_t n, ChannelGain& out);
// GAIN_MULTI_GET reply: pst, n, n x {gain s16, mute, phase}. Writes up to maxOut entries.
bool decGains(const uint8_t* p, size_t n, ChannelGain* out, size_t maxOut, size_t& count);

struct PresetInfo {
  uint8_t startup = 0;
  uint8_t current = 0;
  uint16_t validMask = 0;
};
bool decPresetInfo(const uint8_t* p, size_t n, PresetInfo& out);

constexpr size_t PRESET_NAME_LEN = 20;
struct PresetNames {
  // names[idx] for idx 0..15; empty string when not reported.
  char names[16][PRESET_NAME_LEN + 1];
  bool present[16];
};
// count, then count x {idx u8, name}. The record size is derived from the length because
// the name width (20 or 22) is unconfirmed; names are cut at the first NUL and trimmed.
bool decPresetNames(const uint8_t* p, size_t n, PresetNames& out);

// VOLTAGE_GET reply: little-endian u16 in centivolts (e.g. 1384 = 13.84 V).
bool decVoltage(const uint8_t* p, size_t n, uint16_t& centiVolts);

}  // namespace sixten
