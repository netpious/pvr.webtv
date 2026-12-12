#include "md5.h"

#include <array>
#include <cstring>

namespace ysp
{
namespace
{

constexpr std::uint32_t kInitA = 0x67452301u;
constexpr std::uint32_t kInitB = 0xefcdab89u;
constexpr std::uint32_t kInitC = 0x98badcfeu;
constexpr std::uint32_t kInitD = 0x10325476u;

constexpr std::array<std::uint32_t, 64> kShifts = {
    7,  12, 17, 22, 7,  12, 17, 22, 7,  12, 17, 22, 7,  12, 17, 22, //
    5,  9,  14, 20, 5,  9,  14, 20, 5,  9,  14, 20, 5,  9,  14, 20, //
    4,  11, 16, 23, 4,  11, 16, 23, 4,  11, 16, 23, 4,  11, 16, 23, //
    6,  10, 15, 21, 6,  10, 15, 21, 6,  10, 15, 21, 6,  10, 15, 21};

constexpr std::array<std::uint32_t, 64> kTable = {
    0xd76aa478u, 0xe8c7b756u, 0x242070dbu, 0xc1bdceeeu, 0xf57c0fafu, 0x4787c62au,
    0xa8304613u, 0xfd469501u, 0x698098d8u, 0x8b44f7afu, 0xffff5bb1u, 0x895cd7beu,
    0x6b901122u, 0xfd987193u, 0xa679438eu, 0x49b40821u, 0xf61e2562u, 0xc040b340u,
    0x265e5a51u, 0xe9b6c7aau, 0xd62f105du, 0x02441453u, 0xd8a1e681u, 0xe7d3fbc8u,
    0x21e1cde6u, 0xc33707d6u, 0xf4d50d87u, 0x455a14edu, 0xa9e3e905u, 0xfcefa3f8u,
    0x676f02d9u, 0x8d2a4c8au, 0xfffa3942u, 0x8771f681u, 0x6d9d6122u, 0xfde5380cu,
    0xa4beea44u, 0x4bdecfa9u, 0xf6bb4b60u, 0xbebfbc70u, 0x289b7ec6u, 0xeaa127fau,
    0xd4ef3085u, 0x04881d05u, 0xd9d4d039u, 0xe6db99e5u, 0x1fa27cf8u, 0xc4ac5665u,
    0xf4292244u, 0x432aff97u, 0xab9423a7u, 0xfc93a039u, 0x655b59c3u, 0x8f0ccc92u,
    0xffeff47du, 0x85845dd1u, 0x6fa87e4fu, 0xfe2ce6e0u, 0xa3014314u, 0x4e0811a1u,
    0xf7537e82u, 0xbd3af235u, 0x2ad7d2bbu, 0xeb86d391u};

inline std::uint32_t RotateLeft(std::uint32_t value, std::uint32_t bits)
{
  return (value << bits) | (value >> (32 - bits));
}

void ProcessBlock(const std::uint8_t* block, std::uint32_t state[4])
{
  std::uint32_t words[16];
  for (int i = 0; i < 16; ++i)
  {
    words[i] = static_cast<std::uint32_t>(block[i * 4]) |
               (static_cast<std::uint32_t>(block[i * 4 + 1]) << 8) |
               (static_cast<std::uint32_t>(block[i * 4 + 2]) << 16) |
               (static_cast<std::uint32_t>(block[i * 4 + 3]) << 24);
  }

  std::uint32_t a = state[0];
  std::uint32_t b = state[1];
  std::uint32_t c = state[2];
  std::uint32_t d = state[3];

  for (std::uint32_t i = 0; i < 64; ++i)
  {
    std::uint32_t f = 0;
    std::uint32_t g = 0;
    if (i < 16)
    {
      f = (b & c) | (~b & d);
      g = i;
    }
    else if (i < 32)
    {
      f = (d & b) | (~d & c);
      g = (5 * i + 1) % 16;
    }
    else if (i < 48)
    {
      f = b ^ c ^ d;
      g = (3 * i + 5) % 16;
    }
    else
    {
      f = c ^ (b | ~d);
      g = (7 * i) % 16;
    }

    const std::uint32_t temp = d;
    d = c;
    c = b;
    b = b + RotateLeft(a + f + kTable[i] + words[g], kShifts[i]);
    a = temp;
  }

  state[0] += a;
  state[1] += b;
  state[2] += c;
  state[3] += d;
}

} // namespace

void Md5(const std::uint8_t* data, std::size_t size, std::uint8_t out[16])
{
  std::uint32_t state[4] = {kInitA, kInitB, kInitC, kInitD};

  const std::size_t fullBlocks = size / 64;
  for (std::size_t i = 0; i < fullBlocks; ++i)
    ProcessBlock(data + i * 64, state);

  std::uint8_t tail[128] = {};
  const std::size_t remainder = size - fullBlocks * 64;
  if (remainder > 0)
    std::memcpy(tail, data + fullBlocks * 64, remainder);
  tail[remainder] = 0x80;

  const std::size_t tailBlocks = remainder + 1 + 8 <= 64 ? 1 : 2;
  const std::size_t totalBits = size * 8;
  for (int i = 0; i < 8; ++i)
    tail[tailBlocks * 64 - 8 + i] = static_cast<std::uint8_t>((totalBits >> (8 * i)) & 0xff);

  for (std::size_t i = 0; i < tailBlocks; ++i)
    ProcessBlock(tail + i * 64, state);

  for (int i = 0; i < 4; ++i)
  {
    out[i * 4] = static_cast<std::uint8_t>(state[i] & 0xff);
    out[i * 4 + 1] = static_cast<std::uint8_t>((state[i] >> 8) & 0xff);
    out[i * 4 + 2] = static_cast<std::uint8_t>((state[i] >> 16) & 0xff);
    out[i * 4 + 3] = static_cast<std::uint8_t>((state[i] >> 24) & 0xff);
  }
}

std::string Md5Hex(const std::string& data)
{
  std::uint8_t digest[16] = {};
  Md5(reinterpret_cast<const std::uint8_t*>(data.data()), data.size(), digest);

  static const char* kHex = "0123456789abcdef";
  std::string out;
  out.reserve(32);
  for (const std::uint8_t byte : digest)
  {
    out.push_back(kHex[byte >> 4]);
    out.push_back(kHex[byte & 0x0f]);
  }
  return out;
}

} // namespace ysp
