#include "xxtea.h"

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace prov
{
namespace
{

constexpr std::uint32_t kDelta = 2654435769u;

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

bool Base64Decode(const std::string& text, std::vector<std::uint8_t>& out)
{
  out.clear();
  out.reserve(text.size() / 4 * 3 + 3);

  std::uint32_t accumulator = 0;
  int bits = 0;
  for (const char c : text)
  {
    if (c == '=')
      break;
    if (std::isspace(static_cast<unsigned char>(c)) != 0)
      continue;

    const int value = Base64Value(c);
    if (value < 0)
      return false;

    accumulator = (accumulator << 6) | static_cast<std::uint32_t>(value);
    bits += 6;
    if (bits >= 8)
    {
      bits -= 8;
      out.push_back(static_cast<std::uint8_t>((accumulator >> bits) & 0xFFu));
    }
  }
  return true;
}

std::vector<std::uint32_t> BytesToWords(const std::vector<std::uint8_t>& bytes, bool includeLength)
{
  const std::size_t count = (bytes.size() + 3) / 4;
  std::vector<std::uint32_t> words(includeLength ? count + 1 : count, 0);
  for (std::size_t i = 0; i < bytes.size(); ++i)
    words[i / 4] |= static_cast<std::uint32_t>(bytes[i]) << ((i & 3) * 8);
  if (includeLength)
    words[count] = static_cast<std::uint32_t>(bytes.size());
  return words;
}

std::uint32_t Mix(std::uint32_t sum,
                  std::uint32_t y,
                  std::uint32_t z,
                  std::uint32_t p,
                  std::uint32_t e,
                  const std::vector<std::uint32_t>& key)
{
  return ((z >> 5 ^ y << 2) + (y >> 3 ^ z << 4)) ^
         ((sum ^ y) + (key[(p & 3u) ^ e] ^ z));
}

void DecryptWords(std::vector<std::uint32_t>& words, const std::vector<std::uint32_t>& key)
{
  const std::uint32_t count = static_cast<std::uint32_t>(words.size());
  if (count < 2)
    return;

  const std::uint32_t rounds = 6 + 52 / count;
  std::uint32_t sum = rounds * kDelta;
  std::uint32_t y = words[0];

  while (sum != 0)
  {
    const std::uint32_t e = (sum >> 2) & 3u;
    for (std::uint32_t p = count - 1; p > 0; --p)
    {
      const std::uint32_t z = words[p - 1];
      y = words[p] -= Mix(sum, y, z, p, e, key);
    }
    const std::uint32_t z = words[count - 1];
    y = words[0] -= Mix(sum, y, z, 0, e, key);
    sum -= kDelta;
  }
}

bool WordsToBytes(const std::vector<std::uint32_t>& words, std::string& out)
{
  if (words.empty())
  {
    out.clear();
    return true;
  }

  const std::size_t count = words.size();
  const std::uint32_t declared = words[count - 1];
  const std::size_t available = (count - 1) * 4;
  if (declared > available)
    return false;

  out.clear();
  out.reserve(declared);
  for (std::size_t i = 0; i < declared; ++i)
  {
    const std::uint32_t word = words[i / 4];
    out.push_back(static_cast<char>((word >> ((i & 3) * 8)) & 0xFFu));
  }
  return true;
}

} // namespace

bool XxteaDecryptToString(const std::string& base64, const std::string& key, std::string& out)
{
  out.clear();

  std::vector<std::uint8_t> cipher;
  if (!Base64Decode(base64, cipher) || cipher.size() < 8)
    return false;

  // The bundle pads the key to at least 16 bytes with zeroes before turning it
  // into little-endian words; a 16-character key therefore yields 4 words.
  std::vector<std::uint8_t> keyBytes(key.begin(), key.end());
  if (keyBytes.size() < 16)
    keyBytes.resize(16, 0);

  std::vector<std::uint32_t> words = BytesToWords(cipher, false);
  const std::vector<std::uint32_t> keyWords = BytesToWords(keyBytes, false);

  DecryptWords(words, keyWords);
  return WordsToBytes(words, out);
}

} // namespace prov
