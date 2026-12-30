#include "sixten_protocol.h"

#include <string.h>

namespace sixten {

const char* cmdName(uint16_t cmd) {
  switch (cmd) {
    case Cmd::ACK: return "ACK";
    case Cmd::DEV_INFO_GET: return "DEV_INFO_GET";
    case Cmd::PRESET_INFO_GET: return "PRESET_INFO_GET";
    case Cmd::PRESET_NAME_MULTI_GET: return "PRESET_NAME_MULTI_GET";
    case Cmd::PRESET_LOAD: return "PRESET_LOAD";
    case Cmd::GAIN_MULTI_GET: return "GAIN_MULTI_GET";
    case Cmd::GAIN_SET: return "GAIN_SET";
    case Cmd::MASTERVOL_GET: return "MASTERVOL_GET";
    case Cmd::MASTERVOL_SET: return "MASTERVOL_SET";
    case Cmd::VOLTAGE_GET: return "VOLTAGE_GET";
    default: return "CMD";
  }
}

bool isSetCmd(uint16_t cmd) {
  // Set ids are ((g+1)<<8)|1 or |2 for the groups this firmware uses, plus the explicit
  // system sets. Only the commands below are ever sent by this firmware.
  switch (cmd) {
    case Cmd::PRESET_LOAD:
    case Cmd::GAIN_SET:
    case Cmd::MASTERVOL_SET:
    case 0x0105:  // PRESET_SAVE
    case 0x0006:  // PASSWORD_SET
      return true;
    default:
      return false;
  }
}

uint16_t expectedReply(uint16_t cmd) { return isSetCmd(cmd) ? Cmd::ACK : cmd; }

bool isMulti(uint16_t cmd) {
  if (cmd == Cmd::PRESET_LOAD || cmd == 0x0604) return true;
  return cmd > 0x0100 && (cmd & 0xFF) == 0x02;
}

uint16_t checksum(const uint8_t* payload, size_t n) {
  uint32_t s = 0;
  for (size_t i = 0; i < n; ++i) s += payload[i];
  return (uint16_t)(0x10000u - (s & 0xFFFFu)) & 0xFFFFu;
}

static inline void put16(uint8_t* p, uint16_t v) {
  p[0] = (uint8_t)(v & 0xFF);
  p[1] = (uint8_t)(v >> 8);
}
static inline uint16_t get16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }

size_t encodeFrame(uint16_t addr, uint16_t cmd, const uint8_t* payload, size_t n, uint8_t* out,
                   size_t cap, uint8_t b1) {
  size_t total = HEADER_LEN + n + 2;
  if (n > 0xFFFF || total > cap) return 0;
  out[0] = SYNC;
  out[1] = b1;
  put16(out + 2, addr);
  put16(out + 4, cmd);
  put16(out + 6, (uint16_t)n);
  if (n) memcpy(out + HEADER_LEN, payload, n);
  put16(out + HEADER_LEN + n, checksum(payload, n));
  return total;
}

// ---- parser -------------------------------------------------------------------------------

void FrameParser::consume(size_t k) {
  if (k >= n_) {
    n_ = 0;
    return;
  }
  memmove(buf_, buf_ + k, n_ - k);
  n_ -= k;
}

void FrameParser::feed(const uint8_t* data, size_t len) {
  while (len) {
    size_t space = sizeof(buf_) - n_;
    if (!space) {  // only possible if the caller never drains; resync rather than overflow
      consume(1);
      ++dropped;
      continue;
    }
    size_t k = len < space ? len : space;
    memcpy(buf_ + n_, data, k);
    n_ += k;
    data += k;
    len -= k;
  }
}

bool FrameParser::next(Frame& out) {
  for (;;) {
    size_t start = 0;
    while (start < n_ && buf_[start] != SYNC) ++start;
    if (start) {
      dropped += (uint32_t)start;
      consume(start);
    }
    if (n_ < HEADER_LEN) return false;
    uint16_t len = get16(buf_ + 6);
    if (len > MAX_PAYLOAD) {
      ++dropped;
      consume(1);
      continue;
    }
    size_t total = HEADER_LEN + len + 2;
    if (n_ < total) return false;
    uint16_t cs = get16(buf_ + HEADER_LEN + len);
    if (cs != checksum(buf_ + HEADER_LEN, len)) {
      ++badChecksums;
      ++dropped;
      consume(1);
      continue;
    }
    out.b1 = buf_[1];
    out.addr = get16(buf_ + 2);
    out.cmd = get16(buf_ + 4);
    out.len = len;
    if (len) memcpy(out.payload, buf_ + HEADER_LEN, len);
    consume(total);
    return true;
  }
}

// ---- encoders ------------------------------------------------------------------------------

size_t encMasterSet(int16_t g, bool mute, bool phase, uint8_t out[4]) {
  put16(out, (uint16_t)g);
  out[2] = mute ? 1 : 0;
  out[3] = phase ? 1 : 0;
  return 4;
}

size_t encGainSet(uint8_t ch, int16_t g, bool mute, bool phase, uint8_t out[6]) {
  out[0] = PST_LIVE;
  out[1] = ch;
  put16(out + 2, (uint16_t)g);
  out[4] = mute ? 1 : 0;
  out[5] = phase ? 1 : 0;
  return 6;
}

size_t encGainMultiGet(uint8_t count, uint8_t out[2]) {
  out[0] = PST_LIVE;
  out[1] = count;
  return 2;
}

size_t encPresetLoad(uint8_t slot, uint8_t out[1]) {
  out[0] = slot;
  return 1;
}

// ---- decoders ------------------------------------------------------------------------------

bool decDeviceInfo(const uint8_t* p, size_t n, DeviceInfo& o) {
  if (n < 9) return false;
  o.proid = get16(p);
  o.addr = p[2];
  for (int i = 0; i < 3; ++i) {
    o.fw[i] = p[3 + i];
    o.date[i] = p[6 + i];
  }
  return true;
}

bool decMaster(const uint8_t* p, size_t n, ChannelGain& o) {
  if (n < 4) return false;
  o.gainCdb = (int16_t)get16(p);
  o.mute = p[2] != 0;
  o.phase = p[3] != 0;
  return true;
}

bool decGains(const uint8_t* p, size_t n, ChannelGain* out, size_t maxOut, size_t& count) {
  count = 0;
  if (n < 2) return false;
  size_t c = p[1];
  if (n < 2 + 4 * c) return false;
  for (size_t i = 0; i < c && i < maxOut; ++i) {
    const uint8_t* r = p + 2 + 4 * i;
    out[i].gainCdb = (int16_t)get16(r);
    out[i].mute = r[2] != 0;
    out[i].phase = r[3] != 0;
  }
  count = c;
  return true;
}

bool decPresetInfo(const uint8_t* p, size_t n, PresetInfo& o) {
  if (n < 4) return false;
  o.startup = p[0];
  o.current = p[1];
  o.validMask = get16(p + 2);
  return true;
}

bool decPresetNames(const uint8_t* p, size_t n, PresetNames& o) {
  memset(&o, 0, sizeof(o));
  if (n < 1) return false;
  size_t c = p[0];
  if (c == 0) return true;
  size_t rec = (n - 1) / c;
  if (rec < 2) return false;
  for (size_t i = 0; i < c; ++i) {
    const uint8_t* r = p + 1 + rec * i;
    uint8_t idx = r[0];
    if (idx >= 16) continue;
    size_t nameLen = rec - 1;
    if (nameLen > PRESET_NAME_LEN) nameLen = PRESET_NAME_LEN;
    char* dst = o.names[idx];
    size_t k = 0;
    for (; k < nameLen && r[1 + k] != 0; ++k) {
      uint8_t ch = r[1 + k];
      dst[k] = (ch >= 32 && ch < 127) ? (char)ch : '?';  // the display font is ASCII
    }
    dst[k] = 0;
    // trim both ends
    while (k && dst[k - 1] == ' ') dst[--k] = 0;
    size_t lead = 0;
    while (dst[lead] == ' ') ++lead;
    if (lead) memmove(dst, dst + lead, k - lead + 1);
    o.present[idx] = true;
  }
  return true;
}

bool decVoltage(const uint8_t* p, size_t n, uint16_t& centiVolts) {
  if (n < 2) return false;
  centiVolts = get16(p);
  return true;
}

}  // namespace sixten
