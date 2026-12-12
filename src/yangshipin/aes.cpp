#include "aes.h"

#include <array>
#include <cstring>
#include <utility>

namespace ysp
{
namespace
{

constexpr std::size_t kBlockSize = 16;
constexpr std::size_t kRounds = 10;

constexpr std::array<std::uint8_t, 256> BuildSbox()
{
  std::array<std::uint8_t, 256> sbox{};
  // Multiplicative inverse in GF(2^8) followed by the affine transform.
  std::uint8_t p = 1;
  std::uint8_t q = 1;
  do
  {
    // p walks the multiplicative group, q is its inverse.
    p = static_cast<std::uint8_t>(p ^ (p << 1) ^ ((p & 0x80) ? 0x1b : 0x00));
    q ^= static_cast<std::uint8_t>(q << 1);
    q ^= static_cast<std::uint8_t>(q << 2);
    q ^= static_cast<std::uint8_t>(q << 4);
    if (q & 0x80)
      q ^= 0x09;

    const std::uint8_t x = static_cast<std::uint8_t>(
        q ^ ((q << 1) | (q >> 7)) ^ ((q << 2) | (q >> 6)) ^ ((q << 3) | (q >> 5)) ^
        ((q << 4) | (q >> 4)));
    sbox[p] = static_cast<std::uint8_t>(x ^ 0x63);
  } while (p != 1);

  sbox[0] = 0x63;
  return sbox;
}

constexpr std::array<std::uint8_t, 256> kSbox = BuildSbox();

constexpr std::array<std::uint8_t, 256> BuildInvSbox()
{
  std::array<std::uint8_t, 256> inverse{};
  for (int i = 0; i < 256; ++i)
    inverse[kSbox[i]] = static_cast<std::uint8_t>(i);
  return inverse;
}

constexpr std::array<std::uint8_t, 256> kInvSbox = BuildInvSbox();

inline std::uint8_t XTime(std::uint8_t value)
{
  return static_cast<std::uint8_t>((value << 1) ^ ((value & 0x80) ? 0x1b : 0x00));
}

inline std::uint8_t Multiply(std::uint8_t a, std::uint8_t b)
{
  std::uint8_t result = 0;
  while (b != 0)
  {
    if (b & 1)
      result ^= a;
    a = XTime(a);
    b = static_cast<std::uint8_t>(b >> 1);
  }
  return result;
}

// Column-major state, as in FIPS-197: state[4 * column + row].
void AddRoundKey(std::uint8_t state[16], const std::uint8_t* roundKey)
{
  for (int i = 0; i < 16; ++i)
    state[i] ^= roundKey[i];
}

void SubBytes(std::uint8_t state[16])
{
  for (int i = 0; i < 16; ++i)
    state[i] = kSbox[state[i]];
}

void ShiftRows(std::uint8_t state[16])
{
  // Row 1 left by 1, row 2 by 2, row 3 by 3.
  for (int row = 1; row < 4; ++row)
  {
    std::uint8_t rowValues[4];
    for (int column = 0; column < 4; ++column)
      rowValues[column] = state[4 * column + row];
    for (int column = 0; column < 4; ++column)
      state[4 * column + row] = rowValues[(column + row) % 4];
  }
}

void MixColumns(std::uint8_t state[16])
{
  for (int column = 0; column < 4; ++column)
  {
    std::uint8_t* c = state + 4 * column;
    const std::uint8_t a0 = c[0];
    const std::uint8_t a1 = c[1];
    const std::uint8_t a2 = c[2];
    const std::uint8_t a3 = c[3];

    c[0] = static_cast<std::uint8_t>(Multiply(a0, 2) ^ Multiply(a1, 3) ^ a2 ^ a3);
    c[1] = static_cast<std::uint8_t>(a0 ^ Multiply(a1, 2) ^ Multiply(a2, 3) ^ a3);
    c[2] = static_cast<std::uint8_t>(a0 ^ a1 ^ Multiply(a2, 2) ^ Multiply(a3, 3));
    c[3] = static_cast<std::uint8_t>(Multiply(a0, 3) ^ a1 ^ a2 ^ Multiply(a3, 2));
  }
}

void ExpandKey(const std::uint8_t* key, std::uint8_t roundKeys[16 * (kRounds + 1)])
{
  std::memcpy(roundKeys, key, 16);

  std::uint8_t rcon = 1;
  for (std::size_t round = 1; round <= kRounds; ++round)
  {
    std::uint8_t temp[4];
    std::memcpy(temp, roundKeys + round * 16 - 4, 4);

    // RotWord + SubWord
    const std::uint8_t first = temp[0];
    temp[0] = kSbox[temp[1]];
    temp[1] = kSbox[temp[2]];
    temp[2] = kSbox[temp[3]];
    temp[3] = kSbox[first];
    temp[0] ^= rcon;
    rcon = XTime(rcon);

    for (int i = 0; i < 4; ++i)
      roundKeys[round * 16 + i] = static_cast<std::uint8_t>(roundKeys[(round - 1) * 16 + i] ^ temp[i]);

    for (std::size_t i = 4; i < 16; ++i)
      roundKeys[round * 16 + i] =
          static_cast<std::uint8_t>(roundKeys[(round - 1) * 16 + i] ^ roundKeys[round * 16 + i - 4]);
  }
}

void EncryptBlock(const std::uint8_t in[16], const std::uint8_t* roundKeys, std::uint8_t out[16])
{
  std::uint8_t state[16];
  std::memcpy(state, in, 16);

  AddRoundKey(state, roundKeys);
  for (std::size_t round = 1; round < kRounds; ++round)
  {
    SubBytes(state);
    ShiftRows(state);
    MixColumns(state);
    AddRoundKey(state, roundKeys + round * 16);
  }
  SubBytes(state);
  ShiftRows(state);
  AddRoundKey(state, roundKeys + kRounds * 16);

  std::memcpy(out, state, 16);
}

void InvSubBytes(std::uint8_t state[16])
{
  for (int i = 0; i < 16; ++i)
    state[i] = kInvSbox[state[i]];
}

void InvShiftRows(std::uint8_t state[16])
{
  // Row 1 right by 1, row 2 by 2, row 3 by 3.
  for (int row = 1; row < 4; ++row)
  {
    std::uint8_t rowValues[4];
    for (int column = 0; column < 4; ++column)
      rowValues[column] = state[4 * column + row];
    for (int column = 0; column < 4; ++column)
      state[4 * column + row] = rowValues[(column - row + 4) % 4];
  }
}

void InvMixColumns(std::uint8_t state[16])
{
  for (int column = 0; column < 4; ++column)
  {
    std::uint8_t* c = state + 4 * column;
    const std::uint8_t a0 = c[0];
    const std::uint8_t a1 = c[1];
    const std::uint8_t a2 = c[2];
    const std::uint8_t a3 = c[3];

    c[0] = static_cast<std::uint8_t>(Multiply(a0, 14) ^ Multiply(a1, 11) ^ Multiply(a2, 13) ^
                                     Multiply(a3, 9));
    c[1] = static_cast<std::uint8_t>(Multiply(a0, 9) ^ Multiply(a1, 14) ^ Multiply(a2, 11) ^
                                     Multiply(a3, 13));
    c[2] = static_cast<std::uint8_t>(Multiply(a0, 13) ^ Multiply(a1, 9) ^ Multiply(a2, 14) ^
                                     Multiply(a3, 11));
    c[3] = static_cast<std::uint8_t>(Multiply(a0, 11) ^ Multiply(a1, 13) ^ Multiply(a2, 9) ^
                                     Multiply(a3, 14));
  }
}

void DecryptBlock(const std::uint8_t in[16], const std::uint8_t* roundKeys, std::uint8_t out[16])
{
  std::uint8_t state[16];
  std::memcpy(state, in, 16);

  AddRoundKey(state, roundKeys + kRounds * 16);
  for (std::size_t round = kRounds - 1; round > 0; --round)
  {
    InvShiftRows(state);
    InvSubBytes(state);
    AddRoundKey(state, roundKeys + round * 16);
    InvMixColumns(state);
  }
  InvShiftRows(state);
  InvSubBytes(state);
  AddRoundKey(state, roundKeys);

  std::memcpy(out, state, 16);
}

} // namespace

std::string Aes128CbcEncrypt(const std::uint8_t* key,
                             std::size_t keySize,
                             const std::uint8_t* iv,
                             std::size_t ivSize,
                             const std::string& plaintext)
{
  std::string cipher;
  if (keySize != 16 || ivSize != 16)
    return cipher;

  std::uint8_t roundKeys[16 * (kRounds + 1)];
  ExpandKey(key, roundKeys);

  // PKCS#7: always append between 1 and 16 bytes.
  std::string padded = plaintext;
  const std::size_t padLength = kBlockSize - (plaintext.size() % kBlockSize);
  padded.append(padLength, static_cast<char>(padLength));

  std::uint8_t previous[16];
  std::memcpy(previous, iv, 16);

  cipher.resize(padded.size());
  for (std::size_t offset = 0; offset < padded.size(); offset += kBlockSize)
  {
    std::uint8_t block[16];
    for (std::size_t i = 0; i < kBlockSize; ++i)
      block[i] = static_cast<std::uint8_t>(padded[offset + i]) ^ previous[i];

    std::uint8_t encrypted[16];
    EncryptBlock(block, roundKeys, encrypted);
    std::memcpy(previous, encrypted, 16);
    std::memcpy(cipher.data() + offset, encrypted, 16);
  }

  return cipher;
}

bool Aes128CbcDecrypt(const std::uint8_t* key,
                      std::size_t keySize,
                      const std::uint8_t* iv,
                      std::size_t ivSize,
                      const std::string& cipher,
                      std::string& plaintext)
{
  plaintext.clear();
  if (keySize != 16 || ivSize != 16 || cipher.size() % kBlockSize != 0 || cipher.empty())
    return false;

  std::uint8_t roundKeys[16 * (kRounds + 1)];
  ExpandKey(key, roundKeys);

  std::uint8_t previous[16];
  std::memcpy(previous, iv, 16);

  std::string padded;
  padded.resize(cipher.size());
  for (std::size_t offset = 0; offset < cipher.size(); offset += kBlockSize)
  {
    std::uint8_t decrypted[16];
    DecryptBlock(reinterpret_cast<const std::uint8_t*>(cipher.data() + offset), roundKeys,
                 decrypted);
    for (std::size_t i = 0; i < kBlockSize; ++i)
      padded[offset + i] = static_cast<char>(decrypted[i] ^ previous[i]);
    std::memcpy(previous, cipher.data() + offset, 16);
  }

  const auto padLength = static_cast<std::size_t>(static_cast<std::uint8_t>(padded.back()));
  if (padLength == 0 || padLength > kBlockSize || padLength > padded.size())
    return false;
  for (std::size_t i = 0; i < padLength; ++i)
  {
    if (static_cast<std::uint8_t>(padded[padded.size() - 1 - i]) != padLength)
      return false;
  }

  padded.resize(padded.size() - padLength);
  plaintext = std::move(padded);
  return true;
}

} // namespace ysp
