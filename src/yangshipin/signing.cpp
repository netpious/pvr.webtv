#include "signing.h"

#include "aes.h"
#include "md5.h"

#include <cstdint>
#include <cstdlib>
#include <random>
#include <string>

namespace ysp
{
namespace
{

// Auth requests are signed with this constant (the site keeps it in plain
// text in its player bundle).
constexpr const char* kAuthSecret = "n@7QKk%YeSjfw%22";

// Live requests are signed with this one. `test=on` switches the site to a
// different value, which the add-on never uses.
constexpr const char* kLiveSecret = "0f$IVHi9Qno?G";

constexpr const char* kTokenAlphabet =
    "ABCDEFGHIJKlMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";

// 62-byte XOR keystream emitted by the site's keygen wasm for the yspticket
// plaintext. It is constant across sessions; only the plaintext changes.
constexpr unsigned char kTicketKey[62] = {
    0x6a, 0x70, 0xe9, 0xac, 0x00, 0x7c, 0xcc, 0x38, 0x4c, 0x0e, 0xa8, 0x8d, 0xfd, 0x22, 0x11, 0xde,
    0xcb, 0x66, 0x49, 0x4b, 0xec, 0x83, 0xbd, 0x61, 0x78, 0xf8, 0x57, 0x32, 0xb2, 0xea, 0xcc, 0x95,
    0x94, 0xe4, 0xe5, 0xab, 0x72, 0x0e, 0xc3, 0xa4, 0x3e, 0xa1, 0xb3, 0xc7, 0x2b, 0x86, 0x19, 0x2f,
    0xf0, 0xdf, 0xea, 0xa9, 0xc3, 0x9f, 0x06, 0xee, 0x99, 0x4d, 0x45, 0x2e, 0x27, 0xbf};

constexpr unsigned char kCKeyKey[16] = {0x48, 0xe5, 0x91, 0x8a, 0x74, 0xae, 0x21, 0xc9,
                                        0x72, 0xb9, 0x0c, 0xce, 0x8a, 0xf6, 0xc8, 0xbe};
constexpr unsigned char kCKeyIv[16] = {0x9a, 0x7e, 0x7d, 0x23, 0x61, 0x02, 0x66, 0xb1,
                                       0xd9, 0xfb, 0xf9, 0x85, 0x81, 0x38, 0x4d, 0x92};

std::mt19937_64& Rng()
{
  static std::mt19937_64 rng([] {
    std::random_device device;
    const std::uint64_t seed = (static_cast<std::uint64_t>(device()) << 32) ^ device();
    return seed;
  }());
  return rng;
}

} // namespace

std::string RandomToken(std::size_t length)
{
  std::string out;
  out.reserve(length);
  std::uniform_int_distribution<int> distribution(0, 61);
  for (std::size_t i = 0; i < length; ++i)
    out.push_back(kTokenAlphabet[distribution(Rng())]);
  return out;
}

std::string RandomHex(std::size_t byteCount)
{
  static const char* kHex = "0123456789abcdef";
  std::uniform_int_distribution<int> distribution(0, 255);

  std::string out;
  out.reserve(byteCount * 2);
  for (std::size_t i = 0; i < byteCount; ++i)
  {
    const int value = distribution(Rng());
    out.push_back(kHex[value >> 4]);
    out.push_back(kHex[value & 0x0f]);
  }
  return out;
}

std::string NewGuid()
{
  // "mw" + 8 + "_" + 9 == 20 characters.
  std::string guid = "mw";
  guid += RandomToken(8);
  guid.push_back('_');
  guid += RandomToken(9);
  return guid;
}

std::string JoinKv(const std::vector<std::pair<std::string, std::string>>& fields,
                   const std::string& secret)
{
  std::string out;
  for (std::size_t i = 0; i < fields.size(); ++i)
  {
    if (i != 0)
      out.push_back('&');
    out += fields[i].first;
    out.push_back('=');
    out += fields[i].second;
  }
  out += secret;
  return out;
}

std::int32_t JavaHash(const std::string& value)
{
  std::int32_t hash = 0;
  for (const char character : value)
    hash = static_cast<std::int32_t>(hash * 31 + static_cast<unsigned char>(character));
  return hash;
}

std::string MakeCKey(const std::string& cnlid, const std::string& guid, long long unixSeconds)
{
  // The plaintext is a pipe-separated description of the client request; the
  // leading hash makes it self-checking server side.
  std::string payload;
  payload.reserve(160);
  payload += "|";
  payload += cnlid;
  payload += "|";
  payload += std::to_string(unixSeconds);
  payload += "|mg3c3b04ba|";
  payload += kAppVersion;
  payload += "|";
  payload += guid;
  payload += "|";
  payload += kPlatform;
  payload += "|https://yangshipin.cn/tv|mozilla/5.0 (windows nt ||Mozilla|Netscape|Win32|";

  const std::string plaintext = "|" + std::to_string(JavaHash(payload)) + payload;
  const std::string cipher =
      Aes128CbcEncrypt(kCKeyKey, sizeof(kCKeyKey), kCKeyIv, sizeof(kCKeyIv), plaintext);

  static const char* kUpperHex = "0123456789ABCDEF";
  std::string out = "--01";
  out.reserve(4 + cipher.size() * 2);
  for (const char raw : cipher)
  {
    const unsigned char byte = static_cast<unsigned char>(raw);
    out.push_back(kUpperHex[byte >> 4]);
    out.push_back(kUpperHex[byte & 0x0f]);
  }
  return out;
}

std::string MakeYspTicket(const std::string& livePid,
                         const std::string& unixSeconds,
                         const std::string& guid,
                         const std::string& appId)
{
  // Fixed 62-byte structure: livepid\0 ts\0 guid(20) \0 appid then zero fill.
  unsigned char plain[62] = {};

  const auto copy = [&plain](const std::string& value, std::size_t offset, std::size_t limit) {
    const std::size_t length = value.size() < limit ? value.size() : limit;
    for (std::size_t i = 0; i < length; ++i)
      plain[offset + i] = static_cast<unsigned char>(value[i]);
  };

  copy(livePid, 0, 9);
  copy(unixSeconds, 10, 10);
  copy(guid, 21, 20);
  copy(appId, 42, 9);

  static const char* kHex = "0123456789abcdef";
  std::string out;
  out.reserve(124);
  for (std::size_t i = 0; i < sizeof(plain); ++i)
  {
    const unsigned char byte = static_cast<unsigned char>(plain[i] ^ kTicketKey[i]);
    out.push_back(kHex[byte >> 4]);
    out.push_back(kHex[byte & 0x0f]);
  }
  return out;
}

std::string MakeOpenapiSignature(const std::string& guid,
                                const std::string& host,
                                const std::string& protocol,
                                const std::string& token,
                                const std::string& input)
{
  std::string material;
  material.reserve(guid.size() + host.size() + token.size() + protocol.size() + input.size() + 48);
  material += guid;
  material += ";";
  material += host;
  material += ";";
  material += token;
  material += ";";
  material += protocol;
  material += ";";
  material += kYspAppId;
  material += ";";
  material += input;
  material += ";";
  return Md5Hex(material);
}

std::string AuthSecret()
{
  return kAuthSecret;
}

std::string LiveSecret()
{
  return kLiveSecret;
}

} // namespace ysp
