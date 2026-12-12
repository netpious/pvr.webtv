#include "crypto.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <random>
#include <vector>

namespace prov
{
namespace
{

// ---------------------------------------------------------------------------
// Base64
// ---------------------------------------------------------------------------

const char* kBase64Alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

int Base64Value(char c)
{
  if (c >= 'A' && c <= 'Z')
    return c - 'A';
  if (c >= 'a' && c <= 'z')
    return c - 'a' + 26;
  if (c >= '0' && c <= '9')
    return c - '0' + 52;
  if (c == '+')
    return 62;
  if (c == '/')
    return 63;
  return -1;
}

// ---------------------------------------------------------------------------
// SHA-256 (FIPS 180-4)
// ---------------------------------------------------------------------------

constexpr std::uint32_t kSha256Round[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4,
    0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
    0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f,
    0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
    0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
    0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
    0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116,
    0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
    0xc67178f2,
};

inline std::uint32_t RotateRight(std::uint32_t value, int bits)
{
  return (value >> bits) | (value << (32 - bits));
}

void Sha256Block(const std::uint8_t* block, std::uint32_t state[8])
{
  std::uint32_t w[64];
  for (int i = 0; i < 16; ++i)
  {
    w[i] = (static_cast<std::uint32_t>(block[i * 4]) << 24) |
           (static_cast<std::uint32_t>(block[i * 4 + 1]) << 16) |
           (static_cast<std::uint32_t>(block[i * 4 + 2]) << 8) |
           static_cast<std::uint32_t>(block[i * 4 + 3]);
  }
  for (int i = 16; i < 64; ++i)
  {
    const std::uint32_t s0 = RotateRight(w[i - 15], 7) ^ RotateRight(w[i - 15], 18) ^ (w[i - 15] >> 3);
    const std::uint32_t s1 = RotateRight(w[i - 2], 17) ^ RotateRight(w[i - 2], 19) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }

  std::uint32_t a = state[0];
  std::uint32_t b = state[1];
  std::uint32_t c = state[2];
  std::uint32_t d = state[3];
  std::uint32_t e = state[4];
  std::uint32_t f = state[5];
  std::uint32_t g = state[6];
  std::uint32_t h = state[7];

  for (int i = 0; i < 64; ++i)
  {
    const std::uint32_t s1 = RotateRight(e, 6) ^ RotateRight(e, 11) ^ RotateRight(e, 25);
    const std::uint32_t ch = (e & f) ^ (~e & g);
    const std::uint32_t temp1 = h + s1 + ch + kSha256Round[i] + w[i];
    const std::uint32_t s0 = RotateRight(a, 2) ^ RotateRight(a, 13) ^ RotateRight(a, 22);
    const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
    const std::uint32_t temp2 = s0 + maj;

    h = g;
    g = f;
    f = e;
    e = d + temp1;
    d = c;
    c = b;
    b = a;
    a = temp1 + temp2;
  }

  state[0] += a;
  state[1] += b;
  state[2] += c;
  state[3] += d;
  state[4] += e;
  state[5] += f;
  state[6] += g;
  state[7] += h;
}

void Sha256(const std::uint8_t* data, std::size_t size, std::uint8_t out[32])
{
  std::uint32_t state[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                            0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};

  std::size_t offset = 0;
  while (size - offset >= 64)
  {
    Sha256Block(data + offset, state);
    offset += 64;
  }

  std::uint8_t tail[128] = {};
  const std::size_t remaining = size - offset;
  if (remaining > 0)
    std::memcpy(tail, data + offset, remaining);
  tail[remaining] = 0x80;

  const std::size_t tailBlocks = remaining + 1 + 8 <= 64 ? 1 : 2;
  const std::uint64_t bitLength = static_cast<std::uint64_t>(size) * 8;
  for (int i = 0; i < 8; ++i)
    tail[tailBlocks * 64 - 1 - i] = static_cast<std::uint8_t>(bitLength >> (i * 8));

  for (std::size_t i = 0; i < tailBlocks; ++i)
    Sha256Block(tail + i * 64, state);

  for (int i = 0; i < 8; ++i)
  {
    out[i * 4] = static_cast<std::uint8_t>(state[i] >> 24);
    out[i * 4 + 1] = static_cast<std::uint8_t>(state[i] >> 16);
    out[i * 4 + 2] = static_cast<std::uint8_t>(state[i] >> 8);
    out[i * 4 + 3] = static_cast<std::uint8_t>(state[i]);
  }
}

std::mt19937& RandomEngine()
{
  static std::mt19937 engine([] {
    std::random_device device;
    std::seed_seq seed{device(), device(), device(), device(), device(), device()};
    return std::mt19937(seed);
  }());
  return engine;
}

// ---------------------------------------------------------------------------
// Minimal big integer with Montgomery modular exponentiation.
//
// The RSA moduli used by the provincial sites are 1024 and 2048 bits, so 64
// 32-bit limbs cover every key. One extra limb is needed because doubling a
// value below a 2048-bit modulus can carry into bit 2048. Values are
// little-endian.
// ---------------------------------------------------------------------------

constexpr std::size_t kMaxLimbs = 65;

struct Big
{
  std::uint32_t limb[kMaxLimbs] = {};
  std::size_t size = 0; // number of significant limbs, 0 for zero
};

void Trim(Big& value)
{
  while (value.size > 0 && value.limb[value.size - 1] == 0)
    --value.size;
}

Big FromBytes(const std::uint8_t* data, std::size_t size)
{
  Big value;
  value.size = (size + 3) / 4;
  if (value.size > kMaxLimbs)
    value.size = kMaxLimbs;

  for (std::size_t i = 0; i < value.size; ++i)
  {
    std::uint32_t word = 0;
    for (int j = 0; j < 4; ++j)
    {
      const std::size_t index = size - 1 - (i * 4 + static_cast<std::size_t>(j));
      if (index < size)
        word |= static_cast<std::uint32_t>(data[index]) << (8 * j);
    }
    value.limb[i] = word;
  }
  Trim(value);
  return value;
}

std::size_t BitLength(const Big& value)
{
  if (value.size == 0)
    return 0;
  std::uint32_t top = value.limb[value.size - 1];
  std::size_t bits = 0;
  while (top != 0)
  {
    ++bits;
    top >>= 1;
  }
  return (value.size - 1) * 32 + bits;
}

std::size_t ByteLength(const Big& value)
{
  return (BitLength(value) + 7) / 8;
}

std::string ToBytes(const Big& value, std::size_t length)
{
  std::string out(length, '\0');
  for (std::size_t i = 0; i < length; ++i)
  {
    const std::size_t wordIndex = i / 4;
    const int shift = static_cast<int>((i % 4) * 8);
    const std::uint32_t word = wordIndex < value.size ? value.limb[wordIndex] : 0;
    out[length - 1 - i] = static_cast<char>((word >> shift) & 0xFF);
  }
  return out;
}

int Compare(const Big& left, const Big& right)
{
  if (left.size != right.size)
    return left.size < right.size ? -1 : 1;
  for (std::size_t i = left.size; i > 0; --i)
  {
    if (left.limb[i - 1] != right.limb[i - 1])
      return left.limb[i - 1] < right.limb[i - 1] ? -1 : 1;
  }
  return 0;
}

// a -= b, requires a >= b.
void SubtractInPlace(Big& a, const Big& b)
{
  std::uint64_t borrow = 0;
  for (std::size_t i = 0; i < a.size; ++i)
  {
    const std::uint64_t subtrahend = (i < b.size ? b.limb[i] : 0) + borrow;
    const std::uint64_t current = a.limb[i];
    if (current < subtrahend)
    {
      a.limb[i] = static_cast<std::uint32_t>(current + (1ULL << 32) - subtrahend);
      borrow = 1;
    }
    else
    {
      a.limb[i] = static_cast<std::uint32_t>(current - subtrahend);
      borrow = 0;
    }
  }
  Trim(a);
}

// a = 2a mod n.
void DoubleModulo(Big& a, const Big& n)
{
  std::uint64_t carry = 0;
  for (std::size_t i = 0; i < a.size; ++i)
  {
    const std::uint64_t sum = (static_cast<std::uint64_t>(a.limb[i]) << 1) + carry;
    a.limb[i] = static_cast<std::uint32_t>(sum);
    carry = sum >> 32;
  }
  if (carry != 0 && a.size < kMaxLimbs)
    a.limb[a.size++] = static_cast<std::uint32_t>(carry);

  if (Compare(a, n) >= 0)
    SubtractInPlace(a, n);
}

std::uint32_t Inverse32(std::uint32_t value)
{
  std::uint32_t x = 1;
  for (int i = 0; i < 5; ++i)
    x *= 2 - value * x;
  return x;
}

// out = a * b * R^-1 mod n, where R = 2^(32*n.size).
void MontgomeryMultiply(const Big& a,
                        const Big& b,
                        const Big& n,
                        std::uint32_t n0inv,
                        Big& out)
{
  const std::size_t length = n.size;
  std::uint32_t t[kMaxLimbs * 2 + 2] = {};

  for (std::size_t i = 0; i < a.size; ++i)
  {
    std::uint64_t carry = 0;
    for (std::size_t j = 0; j < b.size; ++j)
    {
      const std::uint64_t sum = static_cast<std::uint64_t>(t[i + j]) +
                                static_cast<std::uint64_t>(a.limb[i]) * b.limb[j] + carry;
      t[i + j] = static_cast<std::uint32_t>(sum);
      carry = sum >> 32;
    }
    std::size_t k = i + b.size;
    std::uint64_t sum = static_cast<std::uint64_t>(t[k]) + carry;
    t[k] = static_cast<std::uint32_t>(sum);
    carry = sum >> 32;
    while (carry != 0)
    {
      ++k;
      sum = static_cast<std::uint64_t>(t[k]) + carry;
      t[k] = static_cast<std::uint32_t>(sum);
      carry = sum >> 32;
    }
  }

  for (std::size_t i = 0; i < length; ++i)
  {
    const std::uint32_t multiplier = t[i] * n0inv;
    std::uint64_t carry = 0;
    for (std::size_t j = 0; j < length; ++j)
    {
      const std::uint64_t sum = static_cast<std::uint64_t>(t[i + j]) +
                                static_cast<std::uint64_t>(multiplier) * n.limb[j] + carry;
      t[i + j] = static_cast<std::uint32_t>(sum);
      carry = sum >> 32;
    }
    std::size_t k = i + length;
    std::uint64_t sum = static_cast<std::uint64_t>(t[k]) + carry;
    t[k] = static_cast<std::uint32_t>(sum);
    carry = sum >> 32;
    while (carry != 0)
    {
      ++k;
      sum = static_cast<std::uint64_t>(t[k]) + carry;
      t[k] = static_cast<std::uint32_t>(sum);
      carry = sum >> 32;
    }
  }

  // Keep the possible carry limb (t[2*length]) so the final conditional
  // subtraction compares the full value. Montgomery guarantees it is below
  // 2n, so one subtraction is enough.
  Big wide;
  wide.size = length;
  for (std::size_t i = 0; i < length; ++i)
    wide.limb[i] = t[length + i];
  if (t[length * 2] != 0)
    wide.limb[wide.size++] = t[length * 2];
  Trim(wide);

  if (Compare(wide, n) >= 0)
    SubtractInPlace(wide, n);

  out = wide;
}

// value = value * R mod n (Montgomery form), by doubling 32*size times.
void ToMontgomery(Big& value, const Big& n)
{
  for (std::size_t i = 0; i < n.size * 32; ++i)
    DoubleModulo(value, n);
}

Big ModPow(Big base, std::uint64_t exponent, const Big& n)
{
  Big result;
  result.size = 1;
  result.limb[0] = 1;
  ToMontgomery(result, n);
  ToMontgomery(base, n);

  const std::uint32_t n0inv = static_cast<std::uint32_t>(0 - Inverse32(n.limb[0]));

  bool started = false;
  for (int bit = 63; bit >= 0; --bit)
  {
    const bool set = ((exponent >> bit) & 1ULL) != 0;
    if (!started && !set)
      continue;
    started = true;

    Big squared;
    MontgomeryMultiply(result, result, n, n0inv, squared);
    result = squared;
    if (set)
    {
      Big multiplied;
      MontgomeryMultiply(result, base, n, n0inv, multiplied);
      result = multiplied;
    }
  }

  Big one;
  one.size = 1;
  one.limb[0] = 1;
  Big plain;
  MontgomeryMultiply(result, one, n, n0inv, plain);
  return plain;
}

// ---------------------------------------------------------------------------
// PEM / DER
// ---------------------------------------------------------------------------

bool ReadTlv(const std::uint8_t*& cursor,
             const std::uint8_t* end,
             std::uint8_t& tag,
             const std::uint8_t*& value,
             std::size_t& length)
{
  if (cursor >= end)
    return false;
  tag = *cursor++;

  if (cursor >= end)
    return false;
  const std::uint8_t first = *cursor++;
  if ((first & 0x80) == 0)
  {
    length = first;
  }
  else
  {
    const int count = first & 0x7F;
    if (count == 0 || count > 4)
      return false;
    length = 0;
    for (int i = 0; i < count; ++i)
    {
      if (cursor >= end)
        return false;
      length = (length << 8) | *cursor++;
    }
  }

  if (length > static_cast<std::size_t>(end - cursor))
    return false;
  value = cursor;
  cursor += length;
  return true;
}

struct RsaKey
{
  Big modulus;
  std::uint64_t exponent = 0;
};

bool ParsePublicKey(const std::string& pem, RsaKey& key)
{
  // Keep only the body between the PEM header and footer. Stripping the dashes
  // alone would leave "BEGIN PUBLIC KEY" in the stream, and its letters are
  // valid Base64 characters, so the decoded DER would be garbage.
  std::size_t bodyBegin = 0;
  std::size_t bodyEnd = pem.size();
  const std::size_t header = pem.find("-----BEGIN");
  if (header != std::string::npos)
  {
    const std::size_t lineEnd = pem.find('\n', header);
    bodyBegin = lineEnd == std::string::npos ? pem.size() : lineEnd + 1;
  }
  const std::size_t footer = pem.find("-----END", bodyBegin);
  if (footer != std::string::npos)
    bodyEnd = footer;

  std::string base64;
  for (std::size_t i = bodyBegin; i < bodyEnd; ++i)
  {
    const char c = pem[i];
    if (c == '\r' || c == '\n' || c == ' ' || c == '\t')
      continue;
    base64.push_back(c);
  }

  std::string der;
  if (!Base64Decode(base64, der))
    return false;

  const auto* bytes = reinterpret_cast<const std::uint8_t*>(der.data());
  const std::uint8_t* cursor = bytes;
  const std::uint8_t* end = bytes + der.size();

  std::uint8_t tag = 0;
  const std::uint8_t* value = nullptr;
  std::size_t length = 0;

  if (!ReadTlv(cursor, end, tag, value, length) || tag != 0x30)
    return false;
  const std::uint8_t* outerEnd = value + length;
  cursor = value;

  // AlgorithmIdentifier
  if (!ReadTlv(cursor, outerEnd, tag, value, length) || tag != 0x30)
    return false;

  // subjectPublicKey BIT STRING
  if (!ReadTlv(cursor, outerEnd, tag, value, length) || tag != 0x03 || length < 1)
    return false;
  const std::uint8_t* bitEnd = value + length;
  cursor = value + 1; // skip the unused-bits byte

  if (!ReadTlv(cursor, bitEnd, tag, value, length) || tag != 0x30)
    return false;
  const std::uint8_t* rsaEnd = value + length;
  cursor = value;

  if (!ReadTlv(cursor, rsaEnd, tag, value, length) || tag != 0x02)
    return false;
  const std::uint8_t* modulusBytes = value;
  std::size_t modulusLength = length;
  while (modulusLength > 0 && modulusBytes[0] == 0)
  {
    ++modulusBytes;
    --modulusLength;
  }
  key.modulus = FromBytes(modulusBytes, modulusLength);
  if (key.modulus.size == 0)
    return false;

  if (!ReadTlv(cursor, rsaEnd, tag, value, length) || tag != 0x02 || length == 0 ||
      length > 8)
    return false;
  key.exponent = 0;
  for (std::size_t i = 0; i < length; ++i)
    key.exponent = (key.exponent << 8) | value[i];

  return key.exponent != 0;
}

} // namespace

std::string Base64Encode(const std::string& value)
{
  std::string out;
  out.reserve((value.size() + 2) / 3 * 4);

  std::size_t offset = 0;
  while (offset + 3 <= value.size())
  {
    const std::uint32_t chunk =
        (static_cast<std::uint32_t>(static_cast<std::uint8_t>(value[offset])) << 16) |
        (static_cast<std::uint32_t>(static_cast<std::uint8_t>(value[offset + 1])) << 8) |
        static_cast<std::uint32_t>(static_cast<std::uint8_t>(value[offset + 2]));
    out.push_back(kBase64Alphabet[(chunk >> 18) & 0x3F]);
    out.push_back(kBase64Alphabet[(chunk >> 12) & 0x3F]);
    out.push_back(kBase64Alphabet[(chunk >> 6) & 0x3F]);
    out.push_back(kBase64Alphabet[chunk & 0x3F]);
    offset += 3;
  }

  const std::size_t remaining = value.size() - offset;
  if (remaining == 1)
  {
    const std::uint32_t chunk =
        static_cast<std::uint32_t>(static_cast<std::uint8_t>(value[offset])) << 16;
    out.push_back(kBase64Alphabet[(chunk >> 18) & 0x3F]);
    out.push_back(kBase64Alphabet[(chunk >> 12) & 0x3F]);
    out.push_back('=');
    out.push_back('=');
  }
  else if (remaining == 2)
  {
    const std::uint32_t chunk =
        (static_cast<std::uint32_t>(static_cast<std::uint8_t>(value[offset])) << 16) |
        (static_cast<std::uint32_t>(static_cast<std::uint8_t>(value[offset + 1])) << 8);
    out.push_back(kBase64Alphabet[(chunk >> 18) & 0x3F]);
    out.push_back(kBase64Alphabet[(chunk >> 12) & 0x3F]);
    out.push_back(kBase64Alphabet[(chunk >> 6) & 0x3F]);
    out.push_back('=');
  }

  return out;
}

bool Base64Decode(const std::string& value, std::string& out)
{
  out.clear();
  std::uint32_t accumulator = 0;
  int bits = 0;
  for (const char c : value)
  {
    if (c == '=')
      break;
    if (c == '\r' || c == '\n' || c == ' ' || c == '\t')
      continue;

    const int digit = Base64Value(c);
    if (digit < 0)
      return false;

    accumulator = (accumulator << 6) | static_cast<std::uint32_t>(digit);
    bits += 6;
    if (bits >= 8)
    {
      bits -= 8;
      out.push_back(static_cast<char>((accumulator >> bits) & 0xFF));
    }
  }
  return !out.empty();
}

std::string Sha256Hex(const std::string& value)
{
  std::uint8_t digest[32];
  Sha256(reinterpret_cast<const std::uint8_t*>(value.data()), value.size(), digest);

  static const char* digits = "0123456789abcdef";
  std::string out;
  out.reserve(64);
  for (const std::uint8_t byte : digest)
  {
    out.push_back(digits[byte >> 4]);
    out.push_back(digits[byte & 0x0F]);
  }
  return out;
}

std::string RandomHex(std::size_t length)
{
  static const char* digits = "0123456789abcdef";
  std::uniform_int_distribution<int> distribution(0, 15);
  std::string out;
  out.reserve(length);
  for (std::size_t i = 0; i < length; ++i)
    out.push_back(digits[distribution(RandomEngine())]);
  return out;
}

std::string RandomAlnum(std::size_t length)
{
  static const char* alphabet = "abcdefghijklmnopqrstuvwxyz0123456789";
  std::uniform_int_distribution<int> distribution(0, 35);
  std::string out;
  out.reserve(length);
  for (std::size_t i = 0; i < length; ++i)
    out.push_back(alphabet[distribution(RandomEngine())]);
  return out;
}

bool RsaPublicEncryptPkcs1(const std::string& pem, const std::string& data, std::string& out)
{
  out.clear();
  RsaKey key;
  if (!ParsePublicKey(pem, key))
    return false;

  const std::size_t modulusLength = ByteLength(key.modulus);
  if (modulusLength < 11 || data.size() + 11 > modulusLength)
    return false;

  // Public-key encryption uses PKCS#1 v1.5 block type 2: 0x00 0x02, at least
  // eight random non-zero padding bytes, 0x00, then the message. (Type 1 is
  // for private-key encryption/signing and the server rejects it.)
  std::string encoded(modulusLength, '\0');
  encoded[0] = '\0';
  encoded[1] = '\x02';
  const std::size_t padding = modulusLength - 3 - data.size();
  std::uniform_int_distribution<int> distribution(1, 255);
  for (std::size_t i = 0; i < padding; ++i)
    encoded[2 + i] = static_cast<char>(distribution(RandomEngine()));
  encoded[2 + padding] = '\0';
  std::memcpy(&encoded[3 + padding], data.data(), data.size());

  const Big message = FromBytes(reinterpret_cast<const std::uint8_t*>(encoded.data()),
                                encoded.size());
  const Big cipher = ModPow(message, key.exponent, key.modulus);
  out = ToBytes(cipher, modulusLength);
  return true;
}

bool RsaPublicDecryptPkcs1(const std::string& pem, const std::string& cipher, std::string& out)
{
  out.clear();
  RsaKey key;
  if (!ParsePublicKey(pem, key))
    return false;

  const std::size_t modulusLength = ByteLength(key.modulus);
  if (modulusLength == 0 || cipher.size() % modulusLength != 0)
    return false;

  for (std::size_t offset = 0; offset < cipher.size(); offset += modulusLength)
  {
    const Big block = FromBytes(reinterpret_cast<const std::uint8_t*>(cipher.data() + offset),
                                modulusLength);
    const Big plain = ModPow(block, key.exponent, key.modulus);
    const std::string encoded = ToBytes(plain, modulusLength);

    if (encoded.size() < 3 || encoded[0] != '\0')
      return false;

    std::size_t separator = 2;
    while (separator < encoded.size() && encoded[separator] != '\0')
      ++separator;
    if (separator >= encoded.size())
      return false;

    out.append(encoded, separator + 1, encoded.size() - separator - 1);
  }

  return !out.empty();
}

} // namespace prov
