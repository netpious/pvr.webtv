#include "cmg.h"

#include <algorithm>
#include <cstring>
#include <utility>

namespace ysp
{
namespace
{

constexpr std::uint32_t kDelta = 0x9E3779B9u;
constexpr int kTeaRounds = 16;
constexpr std::size_t kCellStart = 32;
constexpr std::size_t kCellSize = 8;
// The player's loop guard: a cell is only touched when its 8 bytes plus nine
// trailing bytes fit, which keeps the CABAC tail intact.
constexpr std::size_t kCellGuard = 17;
constexpr std::size_t kMinNalSize = 129;

constexpr std::uint32_t kStepBase[6] = {160, 192, 224, 256, 288, 320};

std::uint32_t ReadLe32(const std::uint8_t* p)
{
  return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
         (static_cast<std::uint32_t>(p[2]) << 16) |
         (static_cast<std::uint32_t>(p[3]) << 24);
}

void WriteLe32(std::uint8_t* p, std::uint32_t value)
{
  p[0] = static_cast<std::uint8_t>(value & 0xFF);
  p[1] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
  p[2] = static_cast<std::uint8_t>((value >> 16) & 0xFF);
  p[3] = static_cast<std::uint8_t>((value >> 24) & 0xFF);
}

void TeaDecryptCell(std::uint8_t* block, const std::uint8_t* key)
{
  std::uint32_t v0 = ReadLe32(block);
  std::uint32_t v1 = ReadLe32(block + 4);
  const std::uint32_t k0 = ReadLe32(key);
  const std::uint32_t k1 = ReadLe32(key + 4);
  const std::uint32_t k2 = ReadLe32(key + 8);
  const std::uint32_t k3 = ReadLe32(key + 12);

  std::uint32_t sum = kDelta * kTeaRounds;
  for (int i = 0; i < kTeaRounds; ++i)
  {
    v1 -= ((v0 << 4) + k2) ^ (v0 + sum) ^ ((v0 >> 5) + k3);
    v0 -= ((v1 << 4) + k0) ^ (v1 + sum) ^ ((v1 >> 5) + k1);
    sum -= kDelta;
  }

  WriteLe32(block, v0);
  WriteLe32(block + 4, v1);
}

void Unescape(const std::uint8_t* input, std::size_t size, std::vector<std::uint8_t>& out)
{
  out.clear();
  out.reserve(size);
  for (std::size_t i = 0; i < size; ++i)
  {
    if (i + 2 < size && input[i] == 0 && input[i + 1] == 0 && input[i + 2] == 3)
    {
      out.push_back(0);
      out.push_back(0);
      i += 2;
    }
    else
    {
      out.push_back(input[i]);
    }
  }
}

// ---------------------------------------------------------------------------
// MPEG-TS helpers
// ---------------------------------------------------------------------------

constexpr std::size_t kTsPacketSize = 188;
constexpr std::uint8_t kSyncByte = 0x47;

struct PacketView
{
  std::uint16_t pid = 0;
  bool payloadUnitStart = false;
  std::uint8_t continuityCounter = 0;
  std::size_t payloadOffset = kTsPacketSize; // kTsPacketSize => no payload
  bool hasAdaptation = false;
  std::uint8_t adaptationFlags = 0;
  bool hasPcr = false;
  std::uint8_t pcr[6] = {};
};

bool ReadPacket(const std::uint8_t* packet, PacketView& view)
{
  if (packet[0] != kSyncByte)
    return false;

  view.pid = static_cast<std::uint16_t>(((packet[1] & 0x1F) << 8) | packet[2]);
  view.payloadUnitStart = (packet[1] & 0x40) != 0;
  const std::uint8_t afc = static_cast<std::uint8_t>((packet[3] >> 4) & 0x03);
  view.continuityCounter = static_cast<std::uint8_t>(packet[3] & 0x0F);
  view.payloadOffset = kTsPacketSize;
  view.hasAdaptation = false;
  view.hasPcr = false;

  if (afc == 0)
    return false;

  if (afc == 2 || afc == 3)
  {
    const std::size_t adaptationLength = packet[4];
    if (adaptationLength > 0)
    {
      view.hasAdaptation = true;
      view.adaptationFlags = packet[5];
      if ((view.adaptationFlags & 0x10) != 0 && adaptationLength >= 7)
      {
        view.hasPcr = true;
        std::memcpy(view.pcr, packet + 6, 6);
      }
    }
    if (afc == 3)
      view.payloadOffset = 5 + adaptationLength;
  }
  else
  {
    view.payloadOffset = 4;
  }

  if (view.payloadOffset >= kTsPacketSize)
    view.payloadOffset = kTsPacketSize;

  return true;
}

// Copies the PSI section that starts at the payload of a PUSI packet.
bool ReadSection(const std::uint8_t* packet, const PacketView& view, std::vector<std::uint8_t>& out)
{
  if (!view.payloadUnitStart || view.payloadOffset >= kTsPacketSize)
    return false;

  const std::size_t pointer = packet[view.payloadOffset];
  const std::size_t start = view.payloadOffset + 1 + pointer;
  if (start + 3 > kTsPacketSize)
    return false;

  const std::size_t sectionLength =
      (static_cast<std::size_t>(packet[start + 1] & 0x0F) << 8 | packet[start + 2]) + 3;
  if (sectionLength < 4 || start + sectionLength > kTsPacketSize)
    return false;

  out.assign(packet + start, packet + start + sectionLength);
  return true;
}

bool FindPmtPid(const std::uint8_t* data, std::size_t packets, std::uint16_t& pmtPid)
{
  std::vector<std::uint8_t> section;
  for (std::size_t i = 0; i < packets; ++i)
  {
    const std::uint8_t* packet = data + i * kTsPacketSize;
    PacketView view;
    if (!ReadPacket(packet, view) || view.pid != 0)
      continue;
    if (!ReadSection(packet, view, section) || section.size() < 12)
      continue;
    if (section[0] != 0x00)
      continue;

    const std::size_t end = section.size() - 4; // strip CRC32
    for (std::size_t offset = 8; offset + 4 <= end; offset += 4)
    {
      const unsigned int program = (section[offset] << 8) | section[offset + 1];
      if (program == 0)
        continue; // network information table
      pmtPid = static_cast<std::uint16_t>(((section[offset + 2] & 0x1F) << 8) | section[offset + 3]);
      return true;
    }
  }
  return false;
}

bool FindVideoPid(const std::uint8_t* data,
                  std::size_t packets,
                  std::uint16_t pmtPid,
                  std::uint16_t& videoPid)
{
  std::vector<std::uint8_t> section;
  for (std::size_t i = 0; i < packets; ++i)
  {
    const std::uint8_t* packet = data + i * kTsPacketSize;
    PacketView view;
    if (!ReadPacket(packet, view) || view.pid != pmtPid)
      continue;
    if (!ReadSection(packet, view, section) || section.size() < 16)
      continue;
    if (section[0] != 0x02)
      continue;

    const std::size_t end = section.size() - 4;
    const std::size_t programInfoLength =
        (static_cast<std::size_t>(section[10] & 0x0F) << 8) | section[11];
    std::size_t offset = 12 + programInfoLength;
    while (offset + 5 <= end)
    {
      const std::uint8_t streamType = section[offset];
      const std::uint16_t pid =
          static_cast<std::uint16_t>(((section[offset + 1] & 0x1F) << 8) | section[offset + 2]);
      const std::size_t infoLength =
          (static_cast<std::size_t>(section[offset + 3] & 0x0F) << 8) | section[offset + 4];
      if (streamType == 0x1B || streamType == 0x24)
      {
        videoPid = pid;
        return true;
      }
      offset += 5 + infoLength;
    }
  }
  return false;
}

struct PesUnit
{
  std::size_t firstPacket = 0;
  std::uint8_t continuityCounter = 0;
  std::vector<std::uint8_t> header; // PES header, start code included
  std::vector<std::uint8_t> es;
  // Packets that carried this PES payload. Anything not listed here (a PES
  // that started before the segment, an unusable unit) is copied verbatim.
  std::vector<std::size_t> packetIndexes;
  std::uint8_t adaptationFlags = 0;
  bool hasPcr = false;
  std::uint8_t pcr[6] = {};
};

// Splits the video PID into PES units and captures the pieces needed to rebuild
// the packet stream (PES header, PCR, adaptation flags).
bool CollectVideoPes(const std::uint8_t* data,
                     std::size_t packets,
                     std::uint16_t videoPid,
                     std::vector<PesUnit>& units)
{
  units.clear();
  std::vector<std::uint8_t> current;
  bool open = false;

  auto flush = [&]() {
    if (!open)
      return;
    open = false;

    PesUnit& unit = units.back();
    if (current.size() < 6 || current[0] != 0 || current[1] != 0 || current[2] != 1)
    {
      units.pop_back(); // not a PES after all; keep the segment as it was
      current.clear();
      return;
    }

    const std::uint8_t streamId = current[3];
    std::size_t headerLength;
    if ((streamId >= 0xBC && streamId <= 0xBF) || streamId == 0xF0 || streamId == 0xF8 ||
        streamId == 0xFF)
      headerLength = 6;
    else
    {
      if (current.size() < 9)
      {
        units.pop_back();
        current.clear();
        return;
      }
      headerLength = 9 + current[8];
    }

    if (headerLength > current.size())
    {
      units.pop_back();
      current.clear();
      return;
    }

    unit.header.assign(current.begin(), current.begin() + headerLength);
    unit.es.assign(current.begin() + headerLength, current.end());
    current.clear();
  };

  for (std::size_t i = 0; i < packets; ++i)
  {
    const std::uint8_t* packet = data + i * kTsPacketSize;
    PacketView view;
    if (!ReadPacket(packet, view))
      continue;

    if (view.pid != videoPid)
    {
      if (open)
        continue; // interleaved packet from another PID
      continue;
    }

    if (view.payloadUnitStart)
    {
      flush();
      PesUnit unit;
      unit.firstPacket = i;
      unit.continuityCounter = view.continuityCounter;
      unit.hasPcr = view.hasPcr;
      if (view.hasPcr)
        std::memcpy(unit.pcr, view.pcr, 6);
      unit.adaptationFlags = view.adaptationFlags;
      units.push_back(unit);
      open = true;
      current.clear();
    }

    if (!open)
      continue;

    if (view.payloadOffset >= kTsPacketSize)
      continue;

    current.insert(current.end(), packet + view.payloadOffset, packet + kTsPacketSize);
    units.back().packetIndexes.push_back(i);
  }

  flush();
  return !units.empty();
}

void AppendPacket(std::uint8_t* packet,
                  std::uint16_t pid,
                  std::uint8_t afcAndCounter,
                  std::size_t adaptationLength,
                  std::uint8_t adaptationFlags,
                  bool withPcr,
                  const std::uint8_t* pcr,
                  const std::uint8_t* payload,
                  std::size_t payloadSize)
{
  std::memset(packet, 0xFF, kTsPacketSize);
  packet[0] = kSyncByte;
  packet[1] = static_cast<std::uint8_t>((pid >> 8) & 0x1F);
  if ((afcAndCounter & 0x40) != 0)
    packet[1] |= 0x40;
  packet[2] = static_cast<std::uint8_t>(pid & 0xFF);
  packet[3] = afcAndCounter;

  std::size_t offset = 4;
  if ((afcAndCounter & 0x20) != 0)
  {
    packet[4] = static_cast<std::uint8_t>(adaptationLength);
    if (adaptationLength > 0)
      packet[5] = adaptationFlags;
    if (withPcr)
      std::memcpy(packet + 6, pcr, 6);
    offset = 5 + adaptationLength;
  }

  if (payloadSize != 0)
    std::memcpy(packet + offset, payload, payloadSize);
}

// Rebuilds the TS packets of one PES unit with the (possibly resized) payload.
void EmitPes(const PesUnit& unit,
             std::uint16_t pid,
             std::uint8_t& continuityCounter,
             std::string& out)
{
  std::vector<std::uint8_t> payload;
  payload.reserve(unit.header.size() + unit.es.size());
  payload.insert(payload.end(), unit.header.begin(), unit.header.end());
  payload.insert(payload.end(), unit.es.begin(), unit.es.end());

  if (payload.size() >= 6)
  {
    const std::uint32_t declared =
        (static_cast<std::uint32_t>(payload[4]) << 8) | payload[5];
    const std::size_t bodyLength = payload.size() - 6;
    std::uint32_t updated = declared == 0 ? 0 : static_cast<std::uint32_t>(bodyLength);
    if (updated > 0xFFFF)
      updated = 0; // unbounded, as the encoder does for large frames
    payload[4] = static_cast<std::uint8_t>((updated >> 8) & 0xFF);
    payload[5] = static_cast<std::uint8_t>(updated & 0xFF);
  }

  std::size_t offset = 0;
  bool firstPacket = true;
  std::uint8_t packet[kTsPacketSize];

  while (offset < payload.size())
  {
    const std::size_t remaining = payload.size() - offset;
    const bool usePcr = firstPacket && unit.hasPcr;
    // First packet and the final short packet carry adaptation stuffing; full
    // middle packets use the whole 184-byte payload area.
    const bool payloadOnly = !firstPacket && remaining >= kTsPacketSize - 4;

    std::size_t take;
    std::size_t adaptationLength = 0;

    if (payloadOnly)
    {
      take = kTsPacketSize - 4;
    }
    else
    {
      const std::size_t overhead = usePcr ? 7 : 1; // length byte (+ flags + PCR)
      take = std::min(remaining, 183 - overhead);
      adaptationLength = 183 - take;
    }

    const std::uint8_t counter = static_cast<std::uint8_t>(continuityCounter & 0x0F);
    continuityCounter = static_cast<std::uint8_t>((continuityCounter + 1) & 0x0F);

    if (payloadOnly)
    {
      AppendPacket(packet, pid,
                   static_cast<std::uint8_t>(0x10 | counter), 0, 0, false, nullptr,
                   payload.data() + offset, take);
    }
    else
    {
      // Only keep flags whose payload we actually reproduce; OPCR/splicing
      // flags would promise extra adaptation field bytes.
      std::uint8_t flags =
          firstPacket ? static_cast<std::uint8_t>(unit.adaptationFlags & 0xE0) : 0;
      if (usePcr)
        flags |= 0x10;
      AppendPacket(packet, pid,
                   static_cast<std::uint8_t>((firstPacket ? 0x40 : 0x00) | 0x30 | counter),
                   adaptationLength, flags, usePcr, unit.pcr, payload.data() + offset, take);
    }

    out.append(reinterpret_cast<const char*>(packet), kTsPacketSize);
    offset += take;
    firstPacket = false;
  }
}

// Returns true when any SPS NAL inside the collected PES units carries the CMG
// live marker. `sawSps` reports whether the segment contains an SPS at all,
// which lets the caller fall back to a raw scan for unusual streams.
bool UnitsHaveScrambleMarker(const std::vector<PesUnit>& units, bool& sawSps)
{
  sawSps = false;
  for (const PesUnit& unit : units)
  {
    const std::uint8_t* bytes = unit.es.data();
    const std::size_t size = unit.es.size();
    std::size_t position = 0;
    while (position + 3 <= size)
    {
      std::size_t start = position;
      while (start + 3 <= size &&
             !(bytes[start] == 0 && bytes[start + 1] == 0 && bytes[start + 2] == 1))
        ++start;
      if (start + 3 > size)
        break;

      const std::size_t nalStart = start + 3;
      std::size_t nalEnd = nalStart;
      while (nalEnd + 3 <= size &&
             !(bytes[nalEnd] == 0 && bytes[nalEnd + 1] == 0 && bytes[nalEnd + 2] == 1))
        ++nalEnd;
      if (nalEnd + 3 > size)
        nalEnd = size;

      if (nalEnd >= nalStart + 3 && (bytes[nalStart] & 0x1F) == 7)
      {
        sawSps = true;
        // The constraint byte sits two bytes after the NAL header and can
        // never be preceded by an emulation-prevention byte.
        const std::uint8_t reserved = static_cast<std::uint8_t>(bytes[nalStart + 2] & 0x03);
        if (reserved == 1 || reserved == 2)
          return true;
      }
      position = nalEnd;
    }
  }
  return false;
}

} // namespace

// The CMG cipher is applied to the already escaped byte stream, so decrypting a
// slice yields a complete EBSP: the "00 00 03" emulation-prevention bytes belong
// to the payload and must not be escaped a second time. Re-escaping them turns
// "00 00 03 xx" into "00 00 03 03 xx"; decoders following the spec then drop one
// byte of the slice and every picture that references it is damaged. Only the
// patterns that would look like a start code are therefore escaped here.
void CmgEscapeForStream(const std::uint8_t* input,
                        std::size_t size,
                        std::vector<std::uint8_t>& out)
{
  out.clear();
  out.reserve(size + size / 64 + 4);
  std::size_t zeros = 0;
  for (std::size_t i = 0; i < size; ++i)
  {
    const std::uint8_t value = input[i];
    if (zeros >= 2 && value <= 2)
    {
      out.push_back(3);
      zeros = 0;
    }
    out.push_back(value);
    zeros = value == 0 ? zeros + 1 : 0;
  }
}

bool CmgDecryptNal(std::vector<std::uint8_t>& nal)
{
  if (nal.size() < kMinNalSize)
    return false;

  const std::uint8_t type = static_cast<std::uint8_t>(nal[0] & 0x1F);
  if (type != 1 && type != 5)
    return false;

  std::vector<std::uint8_t> rbsp;
  Unescape(nal.data(), nal.size(), rbsp);

  const std::size_t keyOffset = type == 5 ? 5 : 1;
  if (rbsp.size() < keyOffset + 16)
    return false;

  std::uint8_t* key = rbsp.data() + keyOffset;
  const std::size_t step = kStepBase[key[0] & 3];

  for (std::size_t offset = kCellStart; offset + kCellSize <= rbsp.size() &&
                                         offset + kCellGuard <= rbsp.size();
       offset += step)
  {
    TeaDecryptCell(rbsp.data() + offset, key);
  }

  std::vector<std::uint8_t> plain;
  CmgEscapeForStream(rbsp.data(), rbsp.size(), plain);
  if (plain == nal)
    return false;

  nal.swap(plain);
  return true;
}

bool CmgSegmentIsScrambled(const std::string& ts)
{
  const std::uint8_t* data = reinterpret_cast<const std::uint8_t*>(ts.data());
  const std::size_t size = ts.size();

  // Look for an SPS NAL in the raw payload bytes. A start code scan is not
  // needed: the constraint byte is a fixed offset from each 00 00 01 67. The
  // reserved bits are zero in every legal SPS, so 1/2 can only be the CMG
  // marker; check every SPS because a segment can repeat it many times.
  for (std::size_t i = 0; i + 6 <= size; ++i)
  {
    if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1 && data[i + 3] == 0x67)
    {
      const std::uint8_t reserved = static_cast<std::uint8_t>(data[i + 5] & 0x03);
      if (reserved == 1 || reserved == 2)
        return true;
    }
  }
  return false;
}

bool CmgDecryptTs(const std::string& input,
                  std::string& output,
                  std::string& error,
                  bool* scrambledOut)
{
  output.clear();
  if (scrambledOut != nullptr)
    *scrambledOut = false;
  if (input.size() < kTsPacketSize || input[0] != static_cast<char>(kSyncByte))
  {
    error = "not an MPEG-TS segment";
    return false;
  }

  const std::uint8_t* data = reinterpret_cast<const std::uint8_t*>(input.data());
  std::size_t packets = input.size() / kTsPacketSize;
  while (packets > 0 && data[(packets - 1) * kTsPacketSize] != kSyncByte)
    --packets;
  if (packets == 0)
  {
    error = "no sync bytes found";
    return false;
  }

  std::uint16_t pmtPid = 0;
  std::uint16_t videoPid = 0;
  if (!FindPmtPid(data, packets, pmtPid))
  {
    error = "PAT not found";
    return false;
  }
  if (!FindVideoPid(data, packets, pmtPid, videoPid))
  {
    error = "PMT has no H.264 stream";
    return false;
  }

  std::vector<PesUnit> units;
  if (!CollectVideoPes(data, packets, videoPid, units))
  {
    error = "no video PES found";
    return false;
  }

  // The site player gates the slice cipher on the CMG marker in the SPS
  // reserved bits. Plenty of channels are broadcast in the clear (CCTV6, some
  // provincial feeds) and keep those bits at zero; running the cipher over
  // them would leave the slice header intact but scramble every residual byte,
  // which decodes into a permanently broken, blocky picture. Leave such
  // segments byte-identical instead of re-muxing them.
  bool sawSps = false;
  const bool scrambled = UnitsHaveScrambleMarker(units, sawSps) ||
                         (!sawSps && CmgSegmentIsScrambled(input));
  if (!scrambled)
  {
    output = input;
    return true;
  }
  if (scrambledOut != nullptr)
    *scrambledOut = true;

  bool changed = false;
  for (PesUnit& unit : units)
  {
    std::size_t position = 0;
    const std::size_t size = unit.es.size();
    std::vector<std::uint8_t> rebuilt;
    rebuilt.reserve(size);

    while (position < size)
    {
      // Locate the next start code.
      std::size_t start = position;
      while (start + 3 <= size &&
             !(unit.es[start] == 0 && unit.es[start + 1] == 0 && unit.es[start + 2] == 1))
        ++start;
      if (start + 3 > size)
      {
        rebuilt.insert(rebuilt.end(), unit.es.begin() + position, unit.es.end());
        position = size;
        break;
      }

      std::size_t codeStart = start;
      if (start > position && unit.es[start - 1] == 0)
        codeStart = start - 1;

      // Bytes before the first start code are copied verbatim.
      if (codeStart > position)
        rebuilt.insert(rebuilt.end(), unit.es.begin() + position, unit.es.begin() + codeStart);

      const std::size_t nalStart = start + 3;
      std::size_t nalEnd = nalStart;
      while (nalEnd + 3 <= size &&
             !(unit.es[nalEnd] == 0 && unit.es[nalEnd + 1] == 0 && unit.es[nalEnd + 2] == 1))
        ++nalEnd;
      if (nalEnd + 3 > size)
        nalEnd = size;
      if (nalEnd > nalStart && unit.es[nalEnd - 1] == 0)
        --nalEnd; // trailing zero belongs to the next start code

      rebuilt.insert(rebuilt.end(), unit.es.begin() + codeStart, unit.es.begin() + nalStart);

      std::vector<std::uint8_t> nal(unit.es.begin() + nalStart, unit.es.begin() + nalEnd);
      if (!nal.empty() && (nal[0] & 0x1F) == 7 && nal.size() > 3)
      {
        const std::uint8_t before = nal[2];
        nal[2] = static_cast<std::uint8_t>(nal[2] & 0xFC);
        changed = changed || nal[2] != before;
      }
      if (CmgDecryptNal(nal))
        changed = true;
      rebuilt.insert(rebuilt.end(), nal.begin(), nal.end());

      position = nalEnd;
    }

    unit.es.swap(rebuilt);
  }

  if (!changed)
  {
    output = input;
    return true;
  }

  // Packets that belong to a usable PES are replaced as a group; anything else
  // (a PES that began before the segment, a PES that failed to parse) is copied
  // verbatim so no data is lost.
  std::vector<bool> consumed(packets, false);
  for (const PesUnit& unit : units)
  {
    for (const std::size_t index : unit.packetIndexes)
    {
      if (index < packets)
        consumed[index] = true;
    }
  }

  output.reserve(input.size() + 4096);
  std::uint8_t continuityCounter = units.front().continuityCounter;
  std::size_t nextUnit = 0;

  for (std::size_t i = 0; i < packets; ++i)
  {
    const std::uint8_t* packet = data + i * kTsPacketSize;
    PacketView view;
    if (!ReadPacket(packet, view))
    {
      error = "corrupt TS packet";
      return false;
    }

    if (view.pid == videoPid && consumed[i])
    {
      if (nextUnit < units.size() && units[nextUnit].firstPacket == i)
      {
        EmitPes(units[nextUnit], videoPid, continuityCounter, output);
        ++nextUnit;
      }
      continue;
    }

    output.append(reinterpret_cast<const char*>(packet), kTsPacketSize);
  }

  return true;
}

} // namespace ysp
