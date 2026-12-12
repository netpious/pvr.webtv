#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ysp
{

// 央视频 (CMG) live streams are scrambled with a light-weight partial cipher:
// every slice NAL keeps its first 32 bytes in the clear, then each `step`-th
// 8-byte cell is TEA-16 (16 rounds) encrypted. The key is read from the slice
// header itself, so no server round trip is needed - the player does the same
// inside its CMGDecModule wasm.
//
//   nal type 1 (P/B):  key = RBSP[1..17], step = BASE[key[0] & 3]
//   nal type 5 (IDR):  key = RBSP[5..21], step = BASE[key[0] & 3]
//   BASE = {160, 192, 224, 256, 288, 320}
//   cells start at RBSP offset 32, 8 bytes each, while offset + 17 <= size
//
// The site marks scrambled SPS by setting constraint_set flags
// (rbps[2] & 3 == 1 or 2); the player uses that as its isLiveDecode gate.

// Escapes a decrypted slice for Annex-B output. The CMG cipher runs on the
// already escaped byte stream, so `00 00 03` is payload data and must survive;
// only `00 00 00` / `00 00 01` / `00 00 02` (start-code lookalikes) get a `03`.
void CmgEscapeForStream(const std::uint8_t* input,
                        std::size_t size,
                        std::vector<std::uint8_t>& out);

// Decrypts one Annex-B NAL unit (start code excluded). Returns true when the
// NAL is a slice and its content changed.
bool CmgDecryptNal(std::vector<std::uint8_t>& nal);

// True when the SPS in the segment carries the CMG live marker. Several
// channels (for example CCTV6 and a few provincial feeds) are broadcast in the
// clear and keep the reserved bits at zero; those segments must not be touched.
bool CmgSegmentIsScrambled(const std::string& ts);

// Rewrites an MPEG-TS segment with the video PID descrambled. The video PES
// packets are re-muxed because descrambling can change a NAL's escaped size
// (a start-code lookalike in the plaintext needs an extra 03); audio/PSI packets
// are copied verbatim. Unscrambled segments are returned byte for byte, so
// `output == input`; `scrambled` (optional) reports which path was taken.
bool CmgDecryptTs(const std::string& input,
                  std::string& output,
                  std::string& error,
                  bool* scrambled = nullptr);

} // namespace ysp
