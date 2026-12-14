#include "live.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <mutex>
#include <vector>

#include "../http.h"
#include "../json.h"
#include "../timeutil.h"
#include "../url.h"
#include "../yangshipin/aes.h"
#include "../yangshipin/md5.h"
#include "crypto.h"
#include "xxtea.h"

namespace prov
{
namespace
{

constexpr const char* kUserAgent =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
    "Chrome/156.0.0.0 Safari/537.36";

// Both 吉林 and 内蒙古 encrypt their API responses with the same XXTEA key.
constexpr const char* kEncryptedListKey = "5b28bae827e651b3";

std::vector<std::string> JsonHeaders(const std::string& referer)
{
  return {
      std::string("Referer: ") + referer,
      std::string("User-Agent: ") + kUserAgent,
      "Accept: application/json, text/plain, */*",
  };
}

bool FetchBody(const std::string& url,
               const std::vector<std::string>& headers,
               int timeoutSeconds,
               std::string& body,
               std::string& error)
{
  return cctv::HttpClient::Get(url, headers, timeoutSeconds, body, error);
}

bool ParseJsonBody(const std::string& body, cctv::json::Value& root, std::string& error)
{
  std::string parseError;
  if (!cctv::json::Parse(body, root, parseError))
  {
    error = "JSON parse error: " + parseError;
    return false;
  }
  return true;
}

bool FetchJsonWithHeaders(const std::string& url,
                          const std::vector<std::string>& headers,
                          int timeoutSeconds,
                          cctv::json::Value& root,
                          std::string& error)
{
  std::string body;
  if (!FetchBody(url, headers, timeoutSeconds, body, error))
    return false;
  return ParseJsonBody(body, root, error);
}

bool FetchJson(const std::string& url,
               const std::string& referer,
               int timeoutSeconds,
               cctv::json::Value& root,
               std::string& error)
{
  return FetchJsonWithHeaders(url, JsonHeaders(referer), timeoutSeconds, root, error);
}

std::string Trim(std::string value)
{
  const std::size_t first = value.find_first_not_of(" \t\r\n");
  if (first == std::string::npos)
    return {};
  const std::size_t last = value.find_last_not_of(" \t\r\n");
  return value.substr(first, last - first + 1);
}

std::string Reverse(const std::string& value)
{
  return std::string(value.rbegin(), value.rend());
}

std::string Base36(long long value)
{
  if (value == 0)
    return "0";

  static const char* digits = "0123456789abcdefghijklmnopqrstuvwxyz";
  std::string out;
  while (value > 0)
  {
    out.push_back(digits[value % 36]);
    value /= 36;
  }
  std::reverse(out.begin(), out.end());
  return out;
}

// Port of the non-`oldkey` branch of tidePlayer.js's jt() day-key generator
// (the site's live player). `channelId` is the liveid from the channel table,
// `dayStartMs` is 00:00 Beijing time today in milliseconds. Shanxi's CDN
// rejects any other key with "dream-error: Day key error".
std::string ShanxiDayKey(const std::string& channelId, long long dayStartMs)
{
  long long d = 0;
  int previous = -1;
  int alternating = 0;
  for (const char c : channelId)
  {
    const int code = static_cast<unsigned char>(c);
    d += code;
    if (previous != -1)
      alternating += previous - code;
    previous = code;
  }
  d += alternating;

  std::string p = Base36(dayStartMs);
  int sum = 0;
  for (const char c : p)
    sum += static_cast<unsigned char>(c);
  p = p.substr(5) + p.substr(0, 5);

  const long long distance = std::llabs(static_cast<long long>(sum) - d);
  const std::string mask = Reverse(Base36(d)) + p;
  const std::string head = mask.substr(0, 4);
  const std::string tail = mask.substr(4);

  std::tm day{};
  cctv::GmtimePortable(static_cast<std::time_t>(dayStartMs / 1000) + cctv::kBeijingOffsetSeconds, day);
  const int parity = day.tm_wday % 2;
  std::string mixed;
  mixed.reserve(channelId.size());
  for (std::size_t r = 0; r < channelId.size(); ++r)
  {
    if (static_cast<int>(r % 2) == parity)
    {
      mixed.push_back(mask[r % mask.size()]);
      continue;
    }

    const char previousChar = r > 0 ? channelId[r - 1] : '\0';
    if (previousChar == '\0')
    {
      mixed.push_back(mask[r]);
      continue;
    }

    const std::size_t position = head.find(previousChar);
    mixed.push_back(position == std::string::npos ? previousChar : tail[position]);
  }

  std::string key = Reverse(Base36(distance)) + mixed;
  key.resize(channelId.size());
  return key;
}

long long BeijingMidnightMs()
{
  const std::time_t now = std::time(nullptr);
  std::tm tm{};
  cctv::GmtimePortable(now + cctv::kBeijingOffsetSeconds, tm);
  tm.tm_hour = 0;
  tm.tm_min = 0;
  tm.tm_sec = 0;
  tm.tm_isdst = 0;
  const std::time_t midnight = cctv::TimegmPortable(tm) - cctv::kBeijingOffsetSeconds;
  return static_cast<long long>(midnight) * 1000LL;
}

// 吉林 and 内蒙古 return the base64 ciphertext either as a bare JSON string
// literal (`"<base64>"`) or wrapped in `{"code":0,"data":"<base64>"}`.
std::string DecodeEncryptedList(const std::string& body, std::string& error)
{
  std::string text = Trim(body);
  if (text.empty())
  {
    error = "empty encrypted response";
    return {};
  }

  if (text.front() == '"')
  {
    if (text.size() < 2 || text.back() != '"')
    {
      error = "unterminated encrypted response";
      return {};
    }
    // Base64 never contains a quote, so stripping the JSON string delimiters is
    // enough; there is nothing to unescape.
    text = text.substr(1, text.size() - 2);
  }
  else if (text.front() == '{')
  {
    cctv::json::Value wrapper;
    std::string parseError;
    if (!cctv::json::Parse(text, wrapper, parseError))
    {
      error = "cannot parse encrypted response: " + parseError;
      return {};
    }
    const cctv::json::Value* data = wrapper.Find("data");
    if (data == nullptr || !data->IsString())
    {
      error = "encrypted response has no data string";
      return {};
    }
    text = data->GetString();
  }

  std::string decoded;
  if (!XxteaDecryptToString(text, kEncryptedListKey, decoded))
  {
    error = "XXTEA decryption failed";
    return {};
  }
  return decoded;
}

long long IntOrString(const cctv::json::Value& value)
{
  if (value.IsNumber())
    return value.GetInt64();
  if (value.IsString())
    return std::strtoll(value.GetString().c_str(), nullptr, 10);
  return 0;
}

std::string LowerHex(long long value)
{
  if (value == 0)
    return "0";

  static const char* digits = "0123456789abcdef";
  std::string out;
  while (value > 0)
  {
    out.push_back(digits[value & 0xF]);
    value >>= 4;
  }
  std::reverse(out.begin(), out.end());
  return out;
}

bool Base64Decode(const std::string& text, std::string& out)
{
  auto valueOf = [](char c) -> int {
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
  };

  out.clear();
  std::uint32_t accumulator = 0;
  int bits = 0;
  for (const char c : text)
  {
    if (c == '=')
      break;
    if (c == '\r' || c == '\n' || c == ' ' || c == '\t')
      continue;

    const int value = valueOf(c);
    if (value < 0)
      return false;

    accumulator = (accumulator << 6) | static_cast<std::uint32_t>(value);
    bits += 6;
    if (bits >= 8)
    {
      bits -= 8;
      out.push_back(static_cast<char>((accumulator >> bits) & 0xFF));
    }
  }
  return !out.empty();
}

// 深圳's key API returns the stream directory as a quoted Base64 string. The
// player swaps the two halves, reverses the result and then decodes it.
std::string ShenzhenStreamKey(const std::string& body, std::string& error)
{
  std::string text = Trim(body);
  if (text.size() >= 2 && text.front() == '"' && text.back() == '"')
    text = text.substr(1, text.size() - 2);

  if (text.empty())
  {
    error = "empty Shenzhen key response";
    return {};
  }

  const std::size_t split = text.size() - text.size() / 2;
  text = text.substr(split) + text.substr(0, split);
  std::reverse(text.begin(), text.end());

  std::string decoded;
  if (!Base64Decode(text, decoded))
  {
    error = "Shenzhen key is not valid Base64";
    return {};
  }
  return decoded;
}

// ---------------------------------------------------------------------------
// Shared helpers for the signed sources.
// ---------------------------------------------------------------------------

std::string DashedDay(int day)
{
  char buffer[16];
  std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d", day / 10000, (day / 100) % 100,
                day % 100);
  return buffer;
}

// Hainan publishes schedule times as Beijing wall-clock strings. The add-on
// may run anywhere, so convert to UTC explicitly instead of using mktime().
long long ParseBeijingDateTime(const std::string& value)
{
  int year = 0;
  int month = 0;
  int day = 0;
  int hour = 0;
  int minute = 0;
  int second = 0;
  if (std::sscanf(value.c_str(), "%d-%d-%d %d:%d:%d", &year, &month, &day, &hour, &minute,
                  &second) != 6)
    return 0;

  std::tm tm{};
  tm.tm_year = year - 1900;
  tm.tm_mon = month - 1;
  tm.tm_mday = day;
  tm.tm_hour = hour;
  tm.tm_min = minute;
  tm.tm_sec = second;
  tm.tm_isdst = 0;
  return static_cast<long long>(cctv::TimegmPortable(tm)) - cctv::kBeijingOffsetSeconds;
}

long long NowMilliseconds()
{
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

std::string FirstPlaylistUri(const std::string& playlist)
{
  std::size_t offset = 0;
  while (offset < playlist.size())
  {
    std::size_t end = playlist.find('\n', offset);
    if (end == std::string::npos)
      end = playlist.size();
    const std::string line = Trim(playlist.substr(offset, end - offset));
    if (!line.empty() && line[0] != '#')
      return line;
    offset = end + 1;
  }
  return {};
}

// 河南: the public list is signed with SHA-256(secret + timestamp). The first
// CDN hop is a master playlist whose child uses an IPv6 literal; rewriting the
// literal to the hostname keeps playback working on IPv4-only boxes.
bool ResolveHenan(const ChannelInfo& channel,
                  int timeoutSeconds,
                  std::string& url,
                  std::string& error)
{
  const long long timestamp = static_cast<long long>(std::time(nullptr));
  const std::string sign = Sha256Hex(std::string("6ca114a836ac7d73") + std::to_string(timestamp));
  const std::vector<std::string> headers = {
      "Referer: https://www.hntv.tv/",
      std::string("User-Agent: ") + kUserAgent,
      "Accept: application/json, text/plain, */*",
      "sign: " + sign,
      "timestamp: " + std::to_string(timestamp),
  };

  const std::string endpoint = "https://pubmod.hntv.tv/program/getAuth/live/class/program/11/";
  std::string response;
  std::string vfsError;
  if (!cctv::HttpClient::GetViaKodiVfs(endpoint, headers, timeoutSeconds, response, vfsError))
  {
    // The standalone checker has no Kodi host; fall back to the native client
    // there (and to WinHTTP on the add-on if Kodi's VFS is unavailable).
    std::string nativeError;
    if (!FetchBody(endpoint, headers, timeoutSeconds, response, nativeError))
    {
      error = nativeError;
      if (!response.empty())
        error += " body: " + response.substr(0, 200);
      if (!vfsError.empty())
        error += "; vfs: " + vfsError;
      return false;
    }
  }

  cctv::json::Value root;
  if (!ParseJsonBody(response, root, error))
    return false;

  if (!root.IsArray())
  {
    error = "Henan response is not an array";
    return false;
  }

  const long long wanted = std::strtoll(channel.key, nullptr, 10);
  std::string stream;
  for (const cctv::json::Value& item : root.GetArray())
  {
    const cctv::json::Value* cid = item.Find("cid");
    if (cid == nullptr || IntOrString(*cid) != wanted)
      continue;

    const cctv::json::Value* streams = item.Find("video_streams");
    if (streams != nullptr && streams->IsArray() && !streams->GetArray().empty() &&
        streams->GetArray().front().IsString())
      stream = streams->GetArray().front().GetString();
    break;
  }

  if (stream.empty())
  {
    error = "Henan list has no stream for " + std::string(channel.key);
    return false;
  }

  if (stream.find("hndt.com/tv/") != std::string::npos)
  {
    std::string master;
    std::string masterError;
    if (FetchBody(stream, headers, timeoutSeconds, master, masterError) &&
        master.rfind("#EXTM3U", 0) == 0)
    {
      std::string child = FirstPlaylistUri(master);
      const std::string prefix = "http://[";
      if (child.rfind(prefix, 0) == 0)
      {
        const std::size_t close = child.find("]/");
        if (close != std::string::npos)
          child = "http://" + child.substr(close + 2);
      }
      if (!child.empty())
        stream = child;
    }
  }

  url = Trim(stream);
  return true;
}

// ---------------------------------------------------------------------------
// 上海 (看看新闻): every API call carries a double-MD5 signature, and the live
// URL is RSA-encrypted per 128-byte block. The CDN binds the stream to the
// browser User-Agent (the token contains its hash), so the same Linux Chrome
// UA is used for the API and for playback.
// ---------------------------------------------------------------------------

constexpr const char* kShanghaiSecret = "28c8edde3d61a0411511d3b1866f0636";

constexpr const char* kShanghaiUa =
    "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) "
    "Chrome/152.0.0.0 Safari/537.36";

// The CDN only accepts tokens minted for this device id; a random M-Uuid
// produces a syntactically valid URL that the stream host rejects with 403.
constexpr const char* kShanghaiDeviceId = "alM-mCPGVdcmGQjYl8-Z-";

constexpr const char* kShanghaiPem =
    "-----BEGIN PUBLIC KEY-----\n"
    "MIGfMA0GCSqGSIb3DQEBAQUAA4GNADCBiQKBgQDP5hzPUW5RFeE2xBT1ERB3hHZI\n"
    "Votn/qatWhgc1eZof09qKjElFN6Nma461ZAwGpX4aezKP8Adh4WJj4u2O54xCXDt\n"
    "wzKRqZO2oNZkuNmF2Va8kLgiEQAAcxYc8JgTN+uQQNpsep4n/o1sArTJooZIF17E\n"
    "tSqSgXDcJ7yDj5rc7wIDAQAB\n"
    "-----END PUBLIC KEY-----";

std::string ShanghaiQuery(const std::vector<std::pair<std::string, std::string>>& params,
                          const std::string& nonce,
                          long long timestamp,
                          std::string& sign)
{
  std::vector<std::pair<std::string, std::string>> all = params;
  all.emplace_back("platform", "pc");
  all.emplace_back("version", "2.48.0");
  all.emplace_back("nonce", nonce);
  all.emplace_back("timestamp", std::to_string(timestamp));
  all.emplace_back("Api-Version", "v1");
  std::sort(all.begin(), all.end(),
            [](const std::pair<std::string, std::string>& left,
               const std::pair<std::string, std::string>& right) {
              return left.first < right.first;
            });

  std::string base;
  for (const auto& item : all)
    base += item.first + "=" + item.second + "&";
  sign = ysp::Md5Hex(ysp::Md5Hex(base + kShanghaiSecret));

  std::string query;
  for (const auto& item : params)
  {
    if (!query.empty())
      query += "&";
    query += cctv::PercentEncode(item.first) + "=" + cctv::PercentEncode(item.second);
  }
  return query;
}

bool ShanghaiGet(const std::string& path,
                 const std::vector<std::pair<std::string, std::string>>& params,
                 int timeoutSeconds,
                 cctv::json::Value& root,
                 std::string& error)
{
  const long long timestamp = static_cast<long long>(std::time(nullptr));
  const std::string nonce = RandomAlnum(8);
  const std::string uuid = kShanghaiDeviceId;
  std::string sign;
  const std::string query = ShanghaiQuery(params, nonce, timestamp, sign);

  std::string url = "https://kapi.kankanews.com" + path;
  if (!query.empty())
    url += "?" + query;

  const std::vector<std::string> headers = {
      "Referer: https://live.kankanews.com/",
      std::string("User-Agent: ") + kShanghaiUa,
      "Accept: application/json, text/plain, */*",
      "platform: pc",
      "version: 2.48.0",
      "nonce: " + nonce,
      "timestamp: " + std::to_string(timestamp),
      "Api-Version: v1",
      "M-Uuid: " + uuid,
      "sign: " + sign,
  };
  return FetchJsonWithHeaders(url, headers, timeoutSeconds, root, error);
}

bool ResolveShanghai(const ChannelInfo& channel,
                     int timeoutSeconds,
                     std::string& url,
                     std::string& error)
{
  const std::string date = DashedDay(cctv::TodayDay());
  cctv::json::Value programs;
  if (!ShanghaiGet("/content/pc/tv/programs",
                   {{"channel_id", channel.key}, {"date", date}}, timeoutSeconds, programs, error))
    return false;

  const cctv::json::Value* result = programs.Find("result");
  const cctv::json::Value* list = result != nullptr ? result->Find("programs") : nullptr;
  if (list == nullptr || !list->IsArray() || list->GetArray().empty())
  {
    error = "Shanghai has no programmes for " + std::string(channel.name);
    return false;
  }

  const long long now = static_cast<long long>(std::time(nullptr));
  const cctv::json::Value* chosen = nullptr;
  for (const cctv::json::Value& item : list->GetArray())
  {
    const cctv::json::Value* start = item.Find("start_time");
    const cctv::json::Value* end = item.Find("end_time");
    if (start == nullptr || end == nullptr)
      continue;
    if (start->GetInt64() <= now && now < end->GetInt64())
    {
      chosen = &item;
      break;
    }
  }
  if (chosen == nullptr)
    chosen = &list->GetArray().front();

  const cctv::json::Value* id = chosen->Find("id");
  if (id == nullptr)
  {
    error = "Shanghai programme has no id";
    return false;
  }
  const std::string programId =
      id->IsString() ? id->GetString() : std::to_string(id->GetInt64());

  cctv::json::Value detail;
  if (!ShanghaiGet("/content/pc/tv/program/detail", {{"channel_program_id", programId}},
                   timeoutSeconds, detail, error))
    return false;

  const cctv::json::Value* detailResult = detail.Find("result");
  const cctv::json::Value* channelInfo =
      detailResult != nullptr ? detailResult->Find("channel_info") : nullptr;
  const cctv::json::Value* address =
      channelInfo != nullptr ? channelInfo->Find("live_address") : nullptr;
  if (address == nullptr || !address->IsString() || address->GetString().empty())
  {
    error = "Shanghai has no live address for " + std::string(channel.name);
    return false;
  }

  std::string cipher;
  if (!Base64Decode(address->GetString(), cipher))
  {
    error = "Shanghai live address is not Base64";
    return false;
  }
  if (!RsaPublicDecryptPkcs1(kShanghaiPem, cipher, url))
  {
    error = "Shanghai RSA decrypt failed";
    return false;
  }
  return true;
}

// ---------------------------------------------------------------------------
// 江苏 (荔枝新闻): a signed JWT opens the channel nav; each stream URL is then
// signed with the fixed tx key. `TT` is the nibble-swapped Unix time.
// ---------------------------------------------------------------------------

constexpr const char* kJiangsuAppId = "3b93c452b851431c8b3a076789ab1e14";
constexpr const char* kJiangsuSecret = "9dd4b0400f6e4d558f2b3497d734c2b4";
constexpr const char* kJiangsuTxKey = "enxG6z6eEWFWKHeTFNQ8";

std::string JiangsuNibbleTime(long long seconds)
{
  const std::uint32_t value = static_cast<std::uint32_t>(seconds);
  std::uint8_t bytes[4] = {static_cast<std::uint8_t>(value & 0xFF),
                           static_cast<std::uint8_t>((value >> 8) & 0xFF),
                           static_cast<std::uint8_t>((value >> 16) & 0xFF),
                           static_cast<std::uint8_t>((value >> 24) & 0xFF)};
  for (int i = 0; i < 4; ++i)
    bytes[i] = static_cast<std::uint8_t>(((0xF0 & bytes[i]) ^ 0xF0) |
                                         ((1 + (0x0F & bytes[i])) & 0x0F));
  const std::uint32_t swapped = static_cast<std::uint32_t>(bytes[3]) |
                                (static_cast<std::uint32_t>(bytes[2]) << 8) |
                                (static_cast<std::uint32_t>(bytes[1]) << 16) |
                                (static_cast<std::uint32_t>(bytes[0]) << 24);
  return std::to_string(static_cast<std::int32_t>(swapped));
}

bool JiangsuToken(int timeoutSeconds, std::string& token, std::string& error)
{
  const std::string uuid = RandomHex(32);
  const long long now = static_cast<long long>(std::time(nullptr));
  const std::string path = std::string("/JwtAuth/GetWebToken?AppID=") + kJiangsuAppId;
  const std::string sortedBody = std::string("appId") + kJiangsuAppId + "platform41uuid" + uuid;
  const std::string sign =
      ysp::Md5Hex(std::string(kJiangsuSecret) + path + sortedBody + std::to_string(now));
  const std::string url = "https://api-auth-lizhi.jstv.com" + path + "&TT=" +
                          JiangsuNibbleTime(now) + "&Sign=" + sign;
  const std::string body = std::string("{\"platform\":41,\"uuid\":\"") + uuid +
                           "\",\"appId\":\"" + kJiangsuAppId + "\"}";

  const std::vector<std::string> headers = {
      "Referer: https://live.jstv.com/",
      std::string("User-Agent: ") + kUserAgent,
      "Content-Type: application/json",
      "Accept: application/json, text/plain, */*",
  };

  std::string response;
  if (!cctv::HttpClient::Post(url, headers, body, timeoutSeconds, response, error))
    return false;

  cctv::json::Value root;
  if (!ParseJsonBody(response, root, error))
    return false;
  const cctv::json::Value* data = root.Find("data");
  const cctv::json::Value* access = data != nullptr ? data->Find("accessToken") : nullptr;
  if (access == nullptr || !access->IsString() || access->GetString().empty())
  {
    error = "Jiangsu token response has no accessToken";
    return false;
  }
  token = access->GetString();
  return true;
}

bool ResolveJiangsu(const ChannelInfo& channel,
                    int timeoutSeconds,
                    std::string& url,
                    std::string& error)
{
  std::string token;
  if (!JiangsuToken(timeoutSeconds, token, error))
    return false;

  const std::vector<std::string> headers = {
      "Referer: https://live.jstv.com/",
      std::string("User-Agent: ") + kUserAgent,
      "Accept: application/json, text/plain, */*",
      "Authorization: Bearer " + token,
  };

  cctv::json::Value root;
  if (!FetchJsonWithHeaders("https://publish-lizhi.jstv.com/nav/8385", headers, timeoutSeconds,
                            root, error))
    return false;

  const cctv::json::Value* data = root.Find("data");
  const cctv::json::Value* articles = data != nullptr ? data->Find("articles") : nullptr;
  if (articles == nullptr || !articles->IsArray())
  {
    error = "Jiangsu nav has no articles";
    return false;
  }

  const std::string wanted = channel.key;
  const cctv::json::Value* chosen = nullptr;
  for (const cctv::json::Value& item : articles->GetArray())
  {
    const cctv::json::Value* id = item.Find("extraId");
    if (id == nullptr)
      continue;
    const std::string idText = id->IsString() ? id->GetString() : std::to_string(id->GetInt64());
    if (idText == wanted)
    {
      chosen = &item;
      break;
    }
  }
  if (chosen == nullptr)
  {
    error = "Jiangsu nav has no channel " + wanted;
    return false;
  }

  const cctv::json::Value* extra = chosen->Find("extraJson");
  const cctv::json::Value* raw = extra != nullptr ? extra->Find("url") : nullptr;
  if (raw == nullptr || !raw->IsString() || raw->GetString().empty())
  {
    error = "Jiangsu channel has no stream url";
    return false;
  }

  const cctv::ParsedUrl parsed = cctv::ParseUrl(raw->GetString());
  if (!parsed.valid)
  {
    error = "Jiangsu stream url is invalid";
    return false;
  }

  std::string path = parsed.target;
  std::string name = path;
  const std::size_t query = name.find('?');
  if (query != std::string::npos)
    name = name.substr(0, query);
  const std::size_t slash = name.rfind('/');
  if (slash != std::string::npos)
    name = name.substr(slash + 1);
  const std::size_t dot = name.rfind('.');
  if (dot != std::string::npos)
    name = name.substr(0, dot);

  const std::string expiry = LowerHex(static_cast<long long>(std::time(nullptr)) + 1800);
  const std::string txSecret = ysp::Md5Hex(std::string(kJiangsuTxKey) + name + expiry);

  url = "https://litchi-play-encrypted-site.jstv.com" + path;
  url += path.find('?') == std::string::npos ? "?" : "&";
  url += "txSecret=" + txSecret + "&txTime=" + expiry;
  return true;
}

// ---------------------------------------------------------------------------
// 山东 (闪电新闻): a pulse endpoint hands out an AES key and a salt; the
// exchange request is AES-CBC encrypted and the response is the stream URL.
// ---------------------------------------------------------------------------

bool ResolveShandong(const ChannelInfo& channel,
                     int timeoutSeconds,
                     std::string& url,
                     std::string& error)
{
  const std::vector<std::string> headers = {
      "Referer: https://v.iqilu.com/",
      std::string("User-Agent: ") + kUserAgent,
      "Accept: application/json, text/plain, */*",
  };

  cctv::json::Value pulse;
  if (!FetchJsonWithHeaders("https://feiying.litenews.cn/api/v1/auth/pulse", headers,
                            timeoutSeconds, pulse, error))
    return false;

  const cctv::json::Value* data = pulse.Find("data");
  const cctv::json::Value* keyValue = data != nullptr ? data->Find("a") : nullptr;
  const cctv::json::Value* saltValue = data != nullptr ? data->Find("b") : nullptr;
  if (keyValue == nullptr || saltValue == nullptr || !keyValue->IsString() ||
      !saltValue->IsString())
  {
    error = "Shandong pulse response is incomplete";
    return false;
  }

  const std::string key = keyValue->GetString();
  if (key.size() != 16)
  {
    error = "Shandong AES key is not 16 bytes";
    return false;
  }

  const long long milliseconds = NowMilliseconds();
  const std::string salt = saltValue->GetString();
  const std::string signature =
      ysp::Md5Hex(std::string(channel.key) + std::to_string(milliseconds) + salt);
  const std::string plain = std::string("{\"channelMark\":\"") + channel.key + "\"}";
  const std::string ivText = "0000000000000000";

  const std::string encrypted =
      ysp::Aes128CbcEncrypt(reinterpret_cast<const std::uint8_t*>(key.data()), key.size(),
                            reinterpret_cast<const std::uint8_t*>(ivText.data()), ivText.size(),
                            plain);
  if (encrypted.empty())
  {
    error = "Shandong AES encrypt failed";
    return false;
  }

  const std::string body = Base64Encode(encrypted);
  const std::vector<std::string> postHeaders = {
      "Referer: https://v.iqilu.com/",
      std::string("User-Agent: ") + kUserAgent,
      "Content-Type: text/plain",
      "Accept: */*",
  };
  const std::string exchangeUrl = "https://feiying.litenews.cn/api/v1/auth/exchange?t=" +
                                  std::to_string(milliseconds) + "&s=" + signature;

  std::string response;
  if (!cctv::HttpClient::Post(exchangeUrl, postHeaders, body, timeoutSeconds, response, error))
    return false;

  std::string encoded = Trim(response);
  if (encoded.size() >= 2 && encoded.front() == '"' && encoded.back() == '"')
    encoded = encoded.substr(1, encoded.size() - 2);

  std::string cipher;
  if (!Base64Decode(encoded, cipher))
  {
    error = "Shandong exchange response is not Base64";
    return false;
  }

  std::string decrypted;
  if (!ysp::Aes128CbcDecrypt(reinterpret_cast<const std::uint8_t*>(key.data()), key.size(),
                             reinterpret_cast<const std::uint8_t*>(ivText.data()), ivText.size(),
                             cipher, decrypted))
  {
    error = "Shandong AES decrypt failed";
    return false;
  }

  cctv::json::Value root;
  if (!ParseJsonBody(decrypted, root, error))
    return false;
  const cctv::json::Value* stream = root.Find("data");
  if (stream == nullptr || !stream->IsString() || stream->GetString().empty())
  {
    error = "Shandong response has no stream url";
    return false;
  }

  url = Trim(stream->GetString());
  return true;
}

// ---------------------------------------------------------------------------
// 新疆 (新疆广播电视台): the channel list is protected by a SHA-256
// proof-of-work and by a day-keyed token table embedded in the site's Nuxt
// bundle. The table is obfuscated with a rotating string array; the rotation is
// recovered from the three anchor keys. The parsed entry is cached per day.
// ---------------------------------------------------------------------------

constexpr const char* kXinjiangPem =
    "-----BEGIN PUBLIC KEY-----\n"
    "MIIBIjANBgkqhkiG9w0BAQEFAAOCAQ8AMIIBCgKCAQEAk/XCV6yBZTM9slljZXq5\n"
    "/2n9dMGktqcBPoTF1F83jO7xYrdVDVF59AE9kXXsy109P23K9P0PaImmm+BZ9+eY\n"
    "U2U4r6kig66vvSJ5LnkIOpb8/g/sTWRJGu4ih6pFEQdwWNj4YuBQiHRY1ayGjiMI\n"
    "icmrWA9CZX/atpN8jsDECO4iRza3ke+5zrcCJUgnrCABz6PH/SaRbh8wRpqGMkjQ\n"
    "eAHiYdq6erIvIyWhf9rLNOK2TYFHQU1JO2tBWQYL6qC16qlwQ8kRARbQpmIBA37L\n"
    "nUYCUdA4A6znDfmkDEQi9mgncjyj591VPWpf2RynLk3SJgDCFPHVGswONlM6lJOW\n"
    "1wIDAQAB\n"
    "-----END PUBLIC KEY-----";

struct XinjiangDayKey
{
  std::string randomString;
  int randomNumber = 0;
};

bool IsJsIdentifierChar(char value)
{
  return (value >= 'a' && value <= 'z') || (value >= 'A' && value <= 'Z') ||
         (value >= '0' && value <= '9') || value == '_' || value == '$';
}

void SkipJsString(const std::string& js, std::size_t& pos)
{
  const char quote = js[pos++];
  while (pos < js.size())
  {
    if (js[pos] == '\\')
    {
      pos += 2;
      continue;
    }
    if (quote == '`' && js[pos] == '$' && pos + 1 < js.size() && js[pos + 1] == '{')
    {
      pos += 2;
      int depth = 1;
      while (pos < js.size() && depth > 0)
      {
        const char c = js[pos];
        if (c == '"' || c == '\'' || c == '`')
        {
          SkipJsString(js, pos);
          continue;
        }
        if (c == '{')
          ++depth;
        else if (c == '}')
          --depth;
        ++pos;
      }
      continue;
    }
    if (js[pos] == quote)
    {
      ++pos;
      return;
    }
    ++pos;
  }
}

// Splits a JavaScript array literal into its top-level elements. The string
// table contains backtick literals with ${...} expressions, so a naive
// quote-only scanner stops in the middle of the array.
bool SplitJsArray(const std::string& js,
                  std::size_t open,
                  std::vector<std::string>& items,
                  std::size_t& close)
{
  items.clear();
  if (open >= js.size() || js[open] != '[')
    return false;

  std::size_t i = open + 1;
  std::size_t itemStart = i;
  int depth = 0;
  while (i < js.size())
  {
    const char c = js[i];
    if (c == '"' || c == '\'' || c == '`')
    {
      SkipJsString(js, i);
      continue;
    }
    if (c == '[' || c == '{' || c == '(')
    {
      ++depth;
      ++i;
      continue;
    }
    if (c == ']')
    {
      if (depth == 0)
      {
        items.push_back(Trim(js.substr(itemStart, i - itemStart)));
        close = i;
        return true;
      }
      --depth;
      ++i;
      continue;
    }
    if (c == '}' || c == ')')
    {
      if (depth > 0)
        --depth;
      ++i;
      continue;
    }
    if (c == ',' && depth == 0)
    {
      items.push_back(Trim(js.substr(itemStart, i - itemStart)));
      itemStart = i + 1;
      ++i;
      continue;
    }
    ++i;
  }
  return false;
}

bool DecodeJsStringLiteral(const std::string& raw, std::string& out)
{
  out.clear();
  if (raw.size() < 2)
    return false;
  const char quote = raw.front();
  if ((quote != '"' && quote != '\'' && quote != '`') || raw.back() != quote)
    return false;

  for (std::size_t i = 1; i + 1 < raw.size(); ++i)
  {
    const char c = raw[i];
    if (c == '\\' && i + 2 < raw.size())
    {
      const char escaped = raw[++i];
      switch (escaped)
      {
        case 'n':
          out.push_back('\n');
          break;
        case 'r':
          out.push_back('\r');
          break;
        case 't':
          out.push_back('\t');
          break;
        case 'b':
          out.push_back('\b');
          break;
        case 'f':
          out.push_back('\f');
          break;
        default:
          out.push_back(escaped);
          break;
      }
      continue;
    }
    if (quote == '`' && c == '$' && i + 2 < raw.size() && raw[i + 1] == '{')
      return false;
    out.push_back(c);
  }
  return true;
}

struct XinjiangJsTable
{
  std::vector<std::string> values;
  std::size_t end = 0;
  int base = 0;
};

struct XinjiangJsAssignment
{
  std::string left;
  std::string right;
};

struct XinjiangJsObject
{
  std::string id;
  std::vector<XinjiangJsAssignment> assignments;
};

// The site rotates the decoder name and its base offset on every build:
//   function jh(t,e){return t=t-486,$i()[t]}
//   const S=jh;
// The table accessor ($i) and any aliases are recovered from those snippets.
bool FindXinjiangDecoder(const std::string& js,
                         std::string& tableFunction,
                         int& base,
                         std::vector<std::string>& aliases)
{
  std::size_t pos = 0;
  while ((pos = js.find("function ", pos)) != std::string::npos)
  {
    std::size_t i = pos + 9;
    const std::size_t nameStart = i;
    while (i < js.size() && IsJsIdentifierChar(js[i]))
      ++i;
    if (i == nameStart)
    {
      ++pos;
      continue;
    }
    const std::string name = js.substr(nameStart, i - nameStart);
    const std::size_t bodyStart = js.find('{', i);
    if (bodyStart == std::string::npos)
      break;
    const std::size_t bodyEnd = std::min(js.size(), bodyStart + 256);
    const std::string body = js.substr(bodyStart, bodyEnd - bodyStart);
    const std::size_t subtract = body.find("t=t-");
    const std::size_t call = body.find("()[t]");
    if (subtract == std::string::npos || call == std::string::npos || call < subtract)
    {
      ++pos;
      continue;
    }
    const int value = std::atoi(body.c_str() + subtract + 4);
    if (value <= 0)
    {
      ++pos;
      continue;
    }
    std::size_t functionEnd = call;
    std::size_t functionStart = functionEnd;
    while (functionStart > 0 && IsJsIdentifierChar(body[functionStart - 1]))
      --functionStart;
    if (functionStart == functionEnd)
    {
      ++pos;
      continue;
    }

    tableFunction = body.substr(functionStart, functionEnd - functionStart);
    base = value;
    aliases.clear();
    aliases.push_back(name);

    std::size_t search = 0;
    while ((search = js.find("const ", search)) != std::string::npos)
    {
      std::size_t p = search + 6;
      while (p < js.size() && (js[p] == ' ' || js[p] == '\t' || js[p] == '\r' || js[p] == '\n'))
        ++p;
      const std::size_t idStart = p;
      while (p < js.size() && IsJsIdentifierChar(js[p]))
        ++p;
      if (p == idStart)
      {
        ++search;
        continue;
      }
      const std::string id = js.substr(idStart, p - idStart);
      while (p < js.size() && (js[p] == ' ' || js[p] == '\t'))
        ++p;
      if (p >= js.size() || js[p] != '=')
      {
        search = p;
        continue;
      }
      ++p;
      while (p < js.size() && (js[p] == ' ' || js[p] == '\t'))
        ++p;
      if (js.compare(p, name.size(), name) == 0 &&
          (p + name.size() >= js.size() || !IsJsIdentifierChar(js[p + name.size()])))
      {
        if (std::find(aliases.begin(), aliases.end(), id) == aliases.end())
          aliases.push_back(id);
      }
      search = p;
    }
    return true;
  }
  return false;
}

bool ParseXinjiangTable(const std::string& js,
                        const std::string& tableFunction,
                        XinjiangJsTable& table)
{
  const std::string marker = "function " + tableFunction + "(";
  const std::size_t functionPos = js.find(marker);
  if (functionPos == std::string::npos)
    return false;

  std::size_t arrayPos = js.find("const t=[", functionPos);
  if (arrayPos == std::string::npos)
    arrayPos = js.find("t=[", functionPos);
  if (arrayPos == std::string::npos)
    return false;

  const std::size_t open = js.find('[', arrayPos);
  if (open == std::string::npos)
    return false;

  std::vector<std::string> rawItems;
  std::size_t close = 0;
  if (!SplitJsArray(js, open, rawItems, close) || rawItems.size() < 16)
    return false;

  table.values.reserve(rawItems.size());
  for (const std::string& item : rawItems)
  {
    std::string value;
    if (!DecodeJsStringLiteral(item, value))
      value.clear();
    table.values.push_back(std::move(value));
  }
  table.end = close;
  return true;
}

void CollectXinjiangObjects(const std::string& js,
                            std::size_t from,
                            std::vector<XinjiangJsObject>& objects)
{
  std::size_t pos = from;
  while ((pos = js.find("const ", pos)) != std::string::npos)
  {
    std::size_t i = pos + 6;
    while (i < js.size() && (js[i] == ' ' || js[i] == '\t' || js[i] == '\r' || js[i] == '\n'))
      ++i;
    const std::size_t idStart = i;
    while (i < js.size() && IsJsIdentifierChar(js[i]))
      ++i;
    if (i == idStart)
    {
      ++pos;
      continue;
    }
    const std::string id = js.substr(idStart, i - idStart);

    std::size_t p = i;
    while (p < js.size() && (js[p] == ' ' || js[p] == '\t'))
      ++p;
    if (p >= js.size() || js[p] != '=')
    {
      pos = i;
      continue;
    }
    ++p;
    while (p < js.size() && (js[p] == ' ' || js[p] == '\t'))
      ++p;
    if (js.compare(p, 2, "{}") != 0)
    {
      pos = p;
      continue;
    }
    p += 2;
    while (p < js.size() && (js[p] == ' ' || js[p] == '\t'))
      ++p;
    if (p >= js.size() || js[p] != ';')
    {
      pos = p;
      continue;
    }
    ++p;

    // Usually the assignments follow immediately. Some builds interleave the
    // decoder function between `const ks={};` and `ks.date=...`, so allow a
    // short gap and require a statement boundary before the identifier.
    std::size_t bodyStart = p;
    const std::size_t searchLimit = std::min(js.size(), p + 2048);
    bool found = false;
    while (bodyStart < searchLimit)
    {
      const std::size_t match = js.find(id, bodyStart);
      if (match == std::string::npos || match >= searchLimit)
        break;
      const std::size_t after = match + id.size();
      const bool boundary = match == p || js[match - 1] == ';' || js[match - 1] == '}' ||
                            js[match - 1] == '\n' || js[match - 1] == '\r';
      if (boundary && after < js.size() && (js[after] == '.' || js[after] == '['))
      {
        bodyStart = match;
        found = true;
        break;
      }
      bodyStart = match + id.size();
    }
    if (!found)
    {
      pos = p;
      continue;
    }

    std::size_t end = bodyStart;
    int depth = 0;
    while (end < js.size())
    {
      const char c = js[end];
      if (c == '"' || c == '\'' || c == '`')
      {
        SkipJsString(js, end);
        continue;
      }
      if (c == '(' || c == '[' || c == '{')
      {
        ++depth;
        ++end;
        continue;
      }
      if (c == ')' || c == ']' || c == '}')
      {
        if (depth > 0)
          --depth;
        ++end;
        continue;
      }
      if (c == ';' && depth == 0)
        break;
      ++end;
    }
    if (end >= js.size())
      break;

    const std::string body = js.substr(bodyStart, end - bodyStart);
    XinjiangJsObject object;
    object.id = id;

    std::size_t partStart = 0;
    int partDepth = 0;
    for (std::size_t k = 0; k <= body.size(); ++k)
    {
      const bool atEnd = k == body.size();
      const char c = atEnd ? ',' : body[k];
      if (!atEnd && (c == '"' || c == '\'' || c == '`'))
      {
        std::size_t skip = k;
        SkipJsString(body, skip);
        k = skip - 1;
        continue;
      }
      if (!atEnd && (c == '(' || c == '[' || c == '{'))
      {
        ++partDepth;
        continue;
      }
      if (!atEnd && (c == ')' || c == ']' || c == '}'))
      {
        if (partDepth > 0)
          --partDepth;
        continue;
      }
      if (c == ',' && partDepth == 0)
      {
        const std::string part = Trim(body.substr(partStart, k - partStart));
        const std::size_t equals = part.find('=');
        if (equals != std::string::npos)
        {
          XinjiangJsAssignment assignment;
          assignment.left = Trim(part.substr(0, equals));
          assignment.right = Trim(part.substr(equals + 1));
          if (!assignment.left.empty() && !assignment.right.empty())
            object.assignments.push_back(std::move(assignment));
        }
        partStart = k + 1;
      }
    }

    if (!object.assignments.empty())
      objects.push_back(std::move(object));
    pos = end + 1;
  }
}

std::size_t WrapTableIndex(long long index, std::size_t size)
{
  long long result = index % static_cast<long long>(size);
  if (result < 0)
    result += static_cast<long long>(size);
  return static_cast<std::size_t>(result);
}

bool IsDigits(const std::string& text)
{
  if (text.empty())
    return false;
  for (const char c : text)
  {
    if (c < '0' || c > '9')
      return false;
  }
  return true;
}

bool EvalXinjiangTableCall(const std::string& expression,
                           const XinjiangJsTable& table,
                           const std::vector<std::string>& aliases,
                           int offset,
                           std::string& value)
{
  const std::string text = Trim(expression);
  for (const std::string& alias : aliases)
  {
    if (text.size() <= alias.size() + 2 || text.compare(0, alias.size(), alias) != 0)
      continue;
    if (text[alias.size()] != '(' || text.back() != ')')
      continue;
    const std::string number =
        Trim(text.substr(alias.size() + 1, text.size() - alias.size() - 2));
    if (!IsDigits(number))
      continue;
    const long long index = std::strtoll(number.c_str(), nullptr, 10) - table.base + offset;
    value = table.values[WrapTableIndex(index, table.values.size())];
    return true;
  }
  return false;
}

bool EvalXinjiangValue(const std::string& expression,
                       const XinjiangJsTable& table,
                       const std::vector<std::string>& aliases,
                       int offset,
                       std::string& value)
{
  const std::string text = Trim(expression);
  if (text.empty())
    return false;
  if (text.front() == '"' || text.front() == '\'' || text.front() == '`')
    return DecodeJsStringLiteral(text, value);
  if (IsDigits(text))
  {
    value = text;
    return true;
  }
  return EvalXinjiangTableCall(text, table, aliases, offset, value);
}

bool EvalXinjiangKey(const std::string& expression,
                     const std::string& id,
                     const XinjiangJsTable& table,
                     const std::vector<std::string>& aliases,
                     int offset,
                     std::string& key)
{
  const std::string text = Trim(expression);
  const std::string prefix = id + ".";
  if (text.rfind(prefix, 0) == 0)
  {
    const std::string member = text.substr(prefix.size());
    if (member == "date" || member == "random_string" || member == "random_number")
    {
      key = member;
      return true;
    }
    return false;
  }

  const std::string bracketPrefix = id + "[";
  if (text.rfind(bracketPrefix, 0) == 0 && text.back() == ']')
  {
    const std::string inner =
        Trim(text.substr(bracketPrefix.size(), text.size() - bracketPrefix.size() - 1));
    if (!inner.empty() && (inner.front() == '"' || inner.front() == '\''))
      return DecodeJsStringLiteral(inner, key);
    return EvalXinjiangTableCall(inner, table, aliases, offset, key);
  }
  return false;
}

bool IsIsoDate(const std::string& value)
{
  if (value.size() != 10 || value[4] != '-' || value[7] != '-')
    return false;
  for (std::size_t i = 0; i < value.size(); ++i)
  {
    if (i != 4 && i != 7 && (value[i] < '0' || value[i] > '9'))
      return false;
  }
  return true;
}

bool ParseXinjiangObjectFields(const XinjiangJsObject& object,
                               const XinjiangJsTable& table,
                               const std::vector<std::string>& aliases,
                               int offset,
                               std::map<std::string, std::string>& fields)
{
  fields.clear();
  for (const XinjiangJsAssignment& assignment : object.assignments)
  {
    std::string key;
    std::string value;
    if (!EvalXinjiangKey(assignment.left, object.id, table, aliases, offset, key) ||
        !EvalXinjiangValue(assignment.right, table, aliases, offset, value))
      return false;
    fields[key] = value;
  }

  const auto date = fields.find("date");
  const auto randomString = fields.find("random_string");
  const auto randomNumber = fields.find("random_number");
  return date != fields.end() && IsIsoDate(date->second) &&
         randomString != fields.end() && randomString->second.size() >= 2 &&
         randomNumber != fields.end() && IsDigits(randomNumber->second);
}

bool ParseXinjiangBundle(const std::string& js, const std::string& today, XinjiangDayKey& out)
{
  std::string tableFunction;
  int base = 0;
  std::vector<std::string> aliases;
  if (!FindXinjiangDecoder(js, tableFunction, base, aliases))
    return false;

  XinjiangJsTable table;
  table.base = base;
  if (!ParseXinjiangTable(js, tableFunction, table))
    return false;

  std::vector<XinjiangJsObject> objects;
  CollectXinjiangObjects(js, table.end + 1, objects);
  if (objects.size() < 8)
    return false;

  // The table is rotated by a per-build offset. Pick the rotation that turns
  // the largest number of daily objects into valid date/string/number triples.
  int bestOffset = -1;
  std::size_t bestCount = 0;
  for (std::size_t candidate = 0; candidate < table.values.size(); ++candidate)
  {
    std::size_t count = 0;
    for (const XinjiangJsObject& object : objects)
    {
      std::map<std::string, std::string> fields;
      if (ParseXinjiangObjectFields(object, table, aliases, static_cast<int>(candidate), fields))
        ++count;
    }
    if (count > bestCount)
    {
      bestCount = count;
      bestOffset = static_cast<int>(candidate);
    }
  }
  if (bestOffset < 0 || bestCount < 8)
    return false;

  for (const XinjiangJsObject& object : objects)
  {
    std::map<std::string, std::string> fields;
    if (!ParseXinjiangObjectFields(object, table, aliases, bestOffset, fields))
      continue;
    if (fields["date"] != today)
      continue;

    const std::string& randomString = fields["random_string"];
    const int number = std::atoi(fields["random_number"].c_str());
    if (number < 0 || static_cast<std::size_t>(number) >= randomString.size())
      continue;

    out.randomString = randomString;
    out.randomNumber = number;
    return true;
  }
  return false;
}

bool FetchXinjiangDayKey(int timeoutSeconds, XinjiangDayKey& out, std::string& error)
{
  static std::mutex mutex;
  static std::string cachedDay;
  static XinjiangDayKey cached;
  static std::chrono::steady_clock::time_point cachedAt;

  const std::string today = DashedDay(cctv::TodayDay());
  {
    std::lock_guard<std::mutex> lock(mutex);
    if (cachedDay == today &&
        std::chrono::steady_clock::now() - cachedAt < std::chrono::hours(6))
    {
      out = cached;
      return true;
    }
  }

  const std::vector<std::string> headers = {
      "Referer: https://www.xjtvs.com.cn/",
      std::string("User-Agent: ") + kUserAgent,
      "Accept: text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8",
  };

  std::string html;
  if (!FetchBody("https://www.xjtvs.com.cn/", headers, timeoutSeconds, html, error))
    return false;

  std::vector<std::string> scripts;
  for (const char* attribute : {"src=\"", "href=\""})
  {
    std::size_t pos = 0;
    while ((pos = html.find(attribute, pos)) != std::string::npos)
    {
      const std::size_t start = pos + std::strlen(attribute);
      const std::size_t end = html.find('"', start);
      if (end == std::string::npos)
        break;
      std::string source = html.substr(start, end - start);
      pos = end + 1;
      if (source.find("_nuxt/") == std::string::npos || source.find(".js") == std::string::npos)
        continue;
      if (source.rfind("http", 0) != 0)
      {
        const bool absolute = !source.empty() && source[0] == '/';
        source = std::string("https://www.xjtvs.com.cn") + (absolute ? "" : "/") + source;
      }
      if (std::find(scripts.begin(), scripts.end(), source) == scripts.end())
        scripts.push_back(source);
    }
  }

  for (const std::string& script : scripts)
  {
    std::string js;
    std::string fetchError;
    if (!FetchBody(script, headers, timeoutSeconds, js, fetchError))
      continue;
    if (js.find("function $i(){") == std::string::npos)
      continue;

    XinjiangDayKey key;
    if (!ParseXinjiangBundle(js, today, key))
      continue;

    {
      std::lock_guard<std::mutex> lock(mutex);
      cachedDay = today;
      cached = key;
      cachedAt = std::chrono::steady_clock::now();
    }
    out = key;
    return true;
  }

  error = "cannot find today's Xinjiang signing table in the site bundle";
  return false;
}

bool ResolveXinjiang(const ChannelInfo& channel,
                     int timeoutSeconds,
                     std::string& url,
                     std::string& error)
{
  const std::vector<std::string> headers = {
      "Referer: https://www.xjtvs.com.cn/",
      std::string("User-Agent: ") + kUserAgent,
      "Accept: application/json, text/plain, */*",
  };

  cctv::json::Value stampRoot;
  if (!FetchJsonWithHeaders("https://slstapi.xjtvs.com.cn/api/Func/Timestamp", headers,
                            timeoutSeconds, stampRoot, error))
  {
    error = "Xinjiang timestamp: " + error;
    return false;
  }
  const cctv::json::Value* stampValue = stampRoot.Find("data");
  if (stampValue == nullptr || !stampValue->IsString())
  {
    error = "Xinjiang timestamp response has no data";
    return false;
  }
  const std::string stamp = stampValue->GetString();

  XinjiangDayKey dayKey;
  if (!FetchXinjiangDayKey(timeoutSeconds, dayKey, error))
  {
    error = "Xinjiang day key: " + error;
    return false;
  }
  const std::string randomString =
      dayKey.randomString.substr(0, dayKey.randomNumber) +
      dayKey.randomString.substr(dayKey.randomNumber + 1);

  const long long milliseconds = NowMilliseconds();
  const std::string guid = Base36(milliseconds) + "-" + RandomAlnum(7);
  std::string guidMark;
  if (guid.size() > 9)
    guidMark = guid.substr(0, 8) + "y" + guid.substr(9);

  const std::string path = "api/TVLiveV100/TVChannelList";
  std::string encrypted;
  if (!RsaPublicEncryptPkcs1(kXinjiangPem, randomString, encrypted))
  {
    error = "Xinjiang RSA encrypt failed";
    return false;
  }
  const std::string sign =
      ysp::Md5Hex(randomString + (dayKey.randomNumber >= 15 ? guidMark : std::string()) + stamp +
                  path) +
      Base64Encode(encrypted);

  const std::string timestamp = std::to_string(milliseconds);
  std::string hash;
  long long proof = 0;
  for (;; ++proof)
  {
    hash = Sha256Hex(timestamp + std::to_string(proof));
    if (hash.rfind("000", 0) == 0)
      break;
    if (proof > 10000000)
    {
      error = "Xinjiang proof of work did not converge";
      return false;
    }
  }

  std::string query = "type=1&json=true&stamp=" + cctv::PercentEncode(stamp) +
                      "&guid=" + cctv::PercentEncode(guid) + "&sign=" + cctv::PercentEncode(sign) +
                      "&x=" + std::to_string(proof) + "&ts=" + timestamp + "&hash=" + hash;

  std::string response;
  if (!FetchBody("https://slstapi.xjtvs.com.cn/" + path + "?" + query, headers, timeoutSeconds,
                 response, error))
  {
    if (!response.empty())
      error += " body: " + response.substr(0, 300);
    error = "Xinjiang list: " + error;
    return false;
  }

  cctv::json::Value root;
  if (!ParseJsonBody(response, root, error))
  {
    error = "Xinjiang list: " + error;
    return false;
  }

  const cctv::json::Value* data = root.Find("data");
  if (data == nullptr || !data->IsArray())
  {
    error = "Xinjiang channel list has no data";
    return false;
  }

  const long long wanted = std::strtoll(channel.key, nullptr, 10);
  for (const cctv::json::Value& item : data->GetArray())
  {
    const cctv::json::Value* id = item.Find("Id");
    if (id == nullptr || IntOrString(*id) != wanted)
      continue;
    const cctv::json::Value* stream = item.Find("PlayStreamUrl");
    if (stream != nullptr && stream->IsString())
      url = Trim(stream->GetString());
    break;
  }

  if (url.empty())
  {
    error = "Xinjiang list has no stream for " + std::string(channel.key);
    return false;
  }
  return true;
}

// ---------------------------------------------------------------------------
// Catch-up (replay) resolvers. These are only called for programmes that have
// already ended; the add-on checks ChannelHasCatchup() first.
// ---------------------------------------------------------------------------

bool ResolveHainanCatchup(const ChannelInfo& channel,
                          long long start,
                          int timeoutSeconds,
                          std::string& url,
                          std::string& error)
{
  if (channel.epg == nullptr || channel.epg[0] == '\0')
  {
    error = "Hainan channel has no EPG id";
    return false;
  }

  // The site keeps seven days of schedules; each entry has its own id, which
  // wbPlayUrl needs. Pick the programme containing the requested start, or the
  // nearest one (remote guides may differ by a minute or two).
  const std::string scheduleUrl =
      "https://www.hnntv.cn/api/schedule/byDay?channelId=" + std::string(channel.epg);
  cctv::json::Value root;
  if (!FetchJson(scheduleUrl, "https://www.hnntv.cn/", timeoutSeconds, root, error))
    return false;

  const cctv::json::Value* days = root.Find("resultSet");
  if (days == nullptr || !days->IsArray())
  {
    error = "Hainan schedule has no resultSet";
    return false;
  }

  const cctv::json::Value* chosen = nullptr;
  long long bestDelta = 1LL << 62;
  for (const cctv::json::Value& day : days->GetArray())
  {
    const cctv::json::Value* schedules = day.Find("schedules");
    if (schedules == nullptr || !schedules->IsArray())
      continue;

    for (const cctv::json::Value& item : schedules->GetArray())
    {
      const cctv::json::Value* begin = item.Find("startDatetime");
      const cctv::json::Value* finish = item.Find("endDatetime");
      if (begin == nullptr || finish == nullptr || !begin->IsString() || !finish->IsString())
        continue;

      const long long itemStart = ParseBeijingDateTime(begin->GetString());
      const long long itemEnd = ParseBeijingDateTime(finish->GetString());
      if (itemStart <= 0 || itemEnd <= itemStart)
        continue;

      if (itemStart <= start && start < itemEnd)
      {
        chosen = &item;
        bestDelta = 0;
        break;
      }

      const long long delta = itemStart > start ? itemStart - start : start - itemStart;
      if (delta < bestDelta)
      {
        bestDelta = delta;
        chosen = &item;
      }
    }
    if (bestDelta == 0)
      break;
  }

  if (chosen == nullptr || bestDelta > 300)
  {
    error = "Hainan schedule has no programme at the requested time";
    return false;
  }

  const cctv::json::Value* id = chosen->Find("id");
  if (id == nullptr)
  {
    error = "Hainan schedule has no id";
    return false;
  }
  const std::string scheduleId =
      id->IsString() ? id->GetString() : std::to_string(id->GetInt64());

  const std::string replayUrl =
      "https://ps.hnntv.cn/ps/wbPlayUrl?scheduleId=" + cctv::PercentEncode(scheduleId) +
      "&channelCode=" + cctv::PercentEncode(channel.key) +
      "&appCode=hnntv&token=&startTime=&endTime=";
  cctv::json::Value replay;
  if (!FetchJson(replayUrl, "https://www.hnntv.cn/", timeoutSeconds, replay, error))
    return false;

  const cctv::json::Value* set = replay.Find("resultSet");
  if (set == nullptr || !set->IsArray() || set->GetArray().empty())
  {
    error = "Hainan replay response has no resultSet";
    return false;
  }
  const cctv::json::Value* item = set->GetArray().front().Find("url");
  if (item == nullptr || !item->IsString() || item->GetString().empty())
  {
    error = "Hainan replay response has no url";
    return false;
  }
  url = Trim(item->GetString());
  return true;
}

bool ResolveShanghaiCatchup(const ChannelInfo& channel,
                            long long start,
                            int timeoutSeconds,
                            std::string& url,
                            std::string& error)
{
  const std::string date = DashedDay(cctv::DayFromTime(static_cast<time_t>(start)));
  cctv::json::Value programs;
  if (!ShanghaiGet("/content/pc/tv/programs", {{"channel_id", channel.key}, {"date", date}},
                   timeoutSeconds, programs, error))
    return false;

  const cctv::json::Value* result = programs.Find("result");
  const cctv::json::Value* list = result != nullptr ? result->Find("programs") : nullptr;
  if (list == nullptr || !list->IsArray() || list->GetArray().empty())
  {
    error = "Shanghai has no programmes for the replay date";
    return false;
  }

  const cctv::json::Value* chosen = nullptr;
  long long bestDelta = 1LL << 62;
  for (const cctv::json::Value& item : list->GetArray())
  {
    const cctv::json::Value* begin = item.Find("start_time");
    const cctv::json::Value* finish = item.Find("end_time");
    if (begin == nullptr || finish == nullptr)
      continue;

    const long long itemStart = begin->GetInt64();
    const long long itemEnd = finish->GetInt64();
    if (itemStart <= start && start < itemEnd)
    {
      chosen = &item;
      bestDelta = 0;
      break;
    }

    const long long delta = itemStart > start ? itemStart - start : start - itemStart;
    if (delta < bestDelta)
    {
      bestDelta = delta;
      chosen = &item;
    }
  }

  if (chosen == nullptr || bestDelta > 300)
  {
    error = "Shanghai has no programme at the requested replay time";
    return false;
  }

  const cctv::json::Value* id = chosen->Find("id");
  if (id == nullptr)
  {
    error = "Shanghai replay programme has no id";
    return false;
  }
  const std::string programId =
      id->IsString() ? id->GetString() : std::to_string(id->GetInt64());

  cctv::json::Value detail;
  if (!ShanghaiGet("/content/pc/tv/program/detail", {{"channel_program_id", programId}},
                   timeoutSeconds, detail, error))
    return false;

  const cctv::json::Value* detailResult = detail.Find("result");
  const cctv::json::Value* channelInfo =
      detailResult != nullptr ? detailResult->Find("channel_info") : nullptr;
  const cctv::json::Value* address =
      channelInfo != nullptr ? channelInfo->Find("shift_address") : nullptr;
  if (address == nullptr || !address->IsString() || address->GetString().empty())
  {
    error = "Shanghai programme has no replay address";
    return false;
  }

  std::string cipher;
  if (!Base64Decode(address->GetString(), cipher))
  {
    error = "Shanghai replay address is not Base64";
    return false;
  }
  if (!RsaPublicDecryptPkcs1(kShanghaiPem, cipher, url))
  {
    error = "Shanghai replay RSA decrypt failed";
    return false;
  }
  return true;
}

bool ResolveJiangsuCatchup(const ChannelInfo& channel,
                           long long start,
                           long long end,
                           int timeoutSeconds,
                           std::string& url,
                           std::string& error)
{
  // Reuse the live resolver: it already fetched a fresh JWT, found this
  // channel's stream path and signed it. Catch-up only changes the query.
  std::string live;
  std::string liveError;
  if (!ResolveJiangsu(channel, timeoutSeconds, live, liveError))
  {
    error = "Jiangsu catch-up: " + liveError;
    return false;
  }

  const std::size_t query = live.find('?');
  const std::string base = query == std::string::npos ? live : live.substr(0, query);
  std::string name = base;
  const std::size_t slash = name.rfind('/');
  if (slash != std::string::npos)
    name = name.substr(slash + 1);
  const std::size_t dot = name.rfind('.');
  if (dot != std::string::npos)
    name = name.substr(0, dot);

  const long long expiryValue = static_cast<long long>(std::time(nullptr)) + 1800;
  const std::string expiry = LowerHex(expiryValue);
  const std::string txSecret = ysp::Md5Hex(std::string(kJiangsuTxKey) + name + expiry);

  url = base + "?txTimeshift=on&tsFormat=unix_s&tsStart=" + std::to_string(start) +
        "&tsEnd=" + std::to_string(end) + "&txSecret=" + txSecret + "&txTime=" + expiry;
  return true;
}

bool ResolveShandongCatchup(const ChannelInfo& channel,
                            long long start,
                            long long end,
                            int timeoutSeconds,
                            std::string& url,
                            std::string& error)
{
  // The web player only offers replay for 山东卫视 (channelid=1 on orgid=21).
  if (channel.key == nullptr || std::string(channel.key) != "24581")
  {
    error = "Shandong only offers catch-up for 山东卫视";
    return false;
  }

  const std::string endpoint = "https://sdxw.iqilu.com/v1/app/play/look/back?start=" +
                               std::to_string(start) + "&end=" + std::to_string(end) +
                               "&channelid=1&orgid=21";
  cctv::json::Value root;
  if (!FetchJson(endpoint, "https://v.iqilu.com/", timeoutSeconds, root, error))
    return false;

  const cctv::json::Value* data = root.Find("data");
  const cctv::json::Value* item = data != nullptr ? data->Find("url") : nullptr;
  if (item == nullptr || !item->IsString() || item->GetString().empty())
  {
    error = "Shandong replay response has no url";
    return false;
  }
  url = Trim(item->GetString());
  return true;
}

} // namespace

bool ShanghaiApiGet(const std::string& path,
                    const std::vector<std::pair<std::string, std::string>>& params,
                    int timeoutSeconds,
                    cctv::json::Value& root,
                    std::string& error)
{
  return ShanghaiGet(path, params, timeoutSeconds, root, error);
}

bool JiangsuAccessToken(int timeoutSeconds, std::string& token, std::string& error)
{
  return JiangsuToken(timeoutSeconds, token, error);
}

void LiveResolver::SetHttpTimeoutSeconds(int seconds)
{
  m_timeoutSeconds = seconds > 0 ? seconds : 12;
}

bool LiveResolver::Resolve(const ChannelInfo& channel, std::string& url, std::string& error)
{
  error.clear();
  url.clear();

  switch (channel.site)
  {
    case Site::Hainan:
    {
      const std::string endpoint =
          "https://ps.hnntv.cn/ps/livePlayUrl?channelCode=" + cctv::PercentEncode(channel.key);
      cctv::json::Value root;
      if (!FetchJson(endpoint, "https://www.hnntv.cn/", m_timeoutSeconds, root, error))
        return false;

      const cctv::json::Value* set = root.Find("resultSet");
      if (!set || !set->IsArray() || set->GetArray().empty())
      {
        error = "Hainan response has no resultSet";
        return false;
      }
      const cctv::json::Value* item = set->GetArray().front().Find("url");
      if (!item || !item->IsString())
      {
        error = "Hainan response has no resultSet[0].url";
        return false;
      }
      url = Trim(item->GetString());
      break;
    }

    case Site::Fujian:
    {
      const std::string endpoint =
          "https://live.fjtv.net/m2o/channel/channel_info.php?channel_id=" + std::string(channel.key);
      cctv::json::Value root;
      if (!FetchJson(endpoint, "https://live.fjtv.net/", m_timeoutSeconds, root, error))
        return false;

      const cctv::json::Value* first = nullptr;
      if (root.IsArray() && !root.GetArray().empty())
        first = &root.GetArray().front();
      else if (root.IsObject())
        first = &root;

      if (first == nullptr)
      {
        error = "Fujian response is not a channel array";
        return false;
      }

      for (const char* key : {"m3u8", "m3u8_hd", "m3u8_sd"})
      {
        const cctv::json::Value* item = first->Find(key);
        if (item && item->IsString() && !item->GetString().empty())
        {
          url = Trim(item->GetString());
          break;
        }
      }
      if (url.empty())
      {
        error = "Fujian response has no m3u8";
        return false;
      }
      break;
    }

    case Site::Chongqing:
    {
      const std::string inner = "https://sjlivecdn.cbg.cn/app_2/_definst_/ls_" + std::string(channel.key) +
                                ".stream/chunklist.m3u8";
      const std::string endpoint =
          "https://web.cbg.cn/live/getLiveUrl?url=" + cctv::PercentEncode(inner);
      cctv::json::Value root;
      if (!FetchJson(endpoint, "https://www.cbg.cn/", m_timeoutSeconds, root, error))
        return false;

      const cctv::json::Value* data = root.Find("data");
      const cctv::json::Value* item = data ? data->Find("url") : nullptr;
      if (!item || !item->IsString() || item->GetString().empty())
      {
        error = "Chongqing response has no data.url";
        return false;
      }
      url = Trim(item->GetString());
      break;
    }

    case Site::Guizhou:
    {
      const std::string endpoint = "https://api.gzstv.com/v1/tv/" + std::string(channel.key) + "/";
      cctv::json::Value root;
      if (!FetchJson(endpoint, "https://www.gzstv.com/", m_timeoutSeconds, root, error))
        return false;

      const cctv::json::Value* item = root.Find("stream_url");
      if (!item || !item->IsString() || item->GetString().empty())
      {
        error = "Guizhou response has no stream_url";
        return false;
      }
      url = Trim(item->GetString());
      break;
    }

    case Site::Shanxi:
    {
      const std::string rate = channel.rate != nullptr && channel.rate[0] != '\0' ? channel.rate : "1000";
      const std::string key = ShanxiDayKey(channel.key, BeijingMidnightMs());
      url = "https://livehhhttps.sxrtv.com/lsdream/" + std::string(channel.key) + "/" + rate + "/" + key +
            ".m3u8";
      break;
    }

    // 内蒙古 (奔腾融媒) and 吉林 share one API shape: a XXTEA-encrypted
    // broadcast list whose `data.indexId` is the channel key and whose
    // `data.streamUrl` is the signed HLS URL. The token in the URL expires, so
    // the list is fetched again for every tune.
    case Site::Neimenggu:
    case Site::Jilin:
    {
      const bool neimenggu = channel.site == Site::Neimenggu;
      const std::string endpoint =
          neimenggu ? "https://api-bt.nmtv.cn/broadcast/list?type=1&size=100"
                    : "https://clientapi.jlntv.cn/broadcast/list?page=1&size=10000&type=1";
      std::vector<std::string> headers =
          JsonHeaders(neimenggu ? "https://www.nmtv.cn/" : "https://www.jlntv.cn/tv");
      headers.emplace_back("Client-Type: web");

      std::string body;
      if (!FetchBody(endpoint, headers, m_timeoutSeconds, body, error))
        return false;

      const std::string decoded = DecodeEncryptedList(body, error);
      if (decoded.empty())
        return false;

      cctv::json::Value root;
      if (!ParseJsonBody(decoded, root, error))
        return false;

      const cctv::json::Value* data = root.Find("data");
      if (data == nullptr || !data->IsArray())
      {
        error = std::string(neimenggu ? "Neimenggu" : "Jilin") + " response has no data array";
        return false;
      }

      const long long wanted = std::strtoll(channel.key, nullptr, 10);
      for (const cctv::json::Value& item : data->GetArray())
      {
        const cctv::json::Value* info = item.Find("data");
        if (info == nullptr)
          continue;

        const cctv::json::Value* indexId = info->Find("indexId");
        if (indexId == nullptr || IntOrString(*indexId) != wanted)
          continue;

        const cctv::json::Value* stream = info->Find("streamUrl");
        if (stream != nullptr && stream->IsString())
          url = Trim(stream->GetString());
        break;
      }

      if (url.empty())
      {
        error = std::string(neimenggu ? "Neimenggu" : "Jilin") + " list has no stream for " +
                channel.key;
        return false;
      }
      break;
    }

    // 江西: a short-lived token from cdnauth.jxgdw.com is appended to the
    // yun-live CDN path. The auth host is behind an Alibaba WAF and the CDN
    // intermittently rejects a freshly issued token, so verify the playlist
    // and retry with a new token before handing the URL to Kodi.
    case Site::Jiangxi:
    {
      // The site uses a fixed 12-hex uuid; only consistency between the auth
      // call and the playback URL matters.
      const std::string uuid = "09903c0ef030";
      std::string authError;
      bool verified = false;
      const std::vector<std::string> probeHeaders = {
          "Referer: https://www.jxntv.cn/",
          std::string("User-Agent: ") + kUserAgent,
          "Accept: */*",
      };

      for (int attempt = 0; attempt < 3 && !verified; ++attempt)
      {
        const long long now = static_cast<long long>(std::time(nullptr));
        const std::string endpoint =
            "https://cdnauth.jxgdw.com/liveauth/pc?t=" + std::to_string(now) +
            "&stream=" + cctv::PercentEncode(channel.key) + "&uuid=" + uuid;

        cctv::json::Value root;
        if (!FetchJson(endpoint, "https://www.jxntv.cn/", m_timeoutSeconds, root, authError))
          continue;

        const cctv::json::Value* token = root.Find("token");
        const cctv::json::Value* issued = root.Find("t");
        if (token == nullptr || !token->IsString() || token->GetString().empty() ||
            issued == nullptr)
        {
          authError = "Jiangxi auth response has no token";
          continue;
        }

        const std::string issuedText =
            issued->IsString() ? issued->GetString() : std::to_string(issued->GetInt64());
        const std::string candidate =
            "https://yun-live.jxtvcn.com.cn/live-jxtv/" + std::string(channel.key) +
            "?source=pc&t=" + issuedText + "&token=" + token->GetString() + "&uuid=" + uuid;

        std::string playlist;
        std::string probeError;
        if (cctv::HttpClient::Get(candidate, probeHeaders, m_timeoutSeconds, playlist, probeError) &&
            playlist.rfind("#EXTM3U", 0) == 0)
        {
          url = candidate;
          verified = true;
          break;
        }

        authError = probeError.empty() ? "Jiangxi playlist is not HLS" : probeError;
        // Keep the newest candidate: Kodi's own curl stack may still be
        // accepted by the WAF even when this WinHTTP probe is not.
        url = candidate;
      }

      if (url.empty())
      {
        error = authError.empty() ? "Jiangxi auth failed" : authError;
        return false;
      }
      if (!verified)
        LogError("Jiangxi playlist was not verified, passing it to Kodi anyway: " + authError);
      break;
    }

    // 云南: getRq returns today's programmes plus a wsSecret/wsTime pair. The
    // CDN only serves the DVR window of a real programme, so the current
    // programme's start/duration is used as the "live" window. The playlist
    // ends when that programme does; the user reselects the channel to move on.
    case Site::Yunnan:
    {
      const std::string endpoint =
          "https://yntv-api.yntv.cn/index/jmd/getRq?name=" + cctv::PercentEncode(channel.key);
      cctv::json::Value root;
      if (!FetchJson(endpoint, "https://www.yntv.cn/", m_timeoutSeconds, root, error))
        return false;

      const cctv::json::Value* token = root.Find("string");
      const cctv::json::Value* issued = root.Find("time");
      const cctv::json::Value* jmd = root.Find("jmd");
      if (token == nullptr || !token->IsString() || issued == nullptr || jmd == nullptr ||
          !jmd->IsArray())
      {
        error = "Yunnan response has no string/time/jmd";
        return false;
      }

      const long long now = static_cast<long long>(std::time(nullptr));
      const cctv::json::Value* current = nullptr;
      const cctv::json::Value* last = nullptr;
      long long lastStart = 0;
      for (const cctv::json::Value& item : jmd->GetArray())
      {
        const cctv::json::Value* start = item.Find("start");
        const cctv::json::Value* duration = item.Find("duration");
        if (start == nullptr || duration == nullptr)
          continue;

        const long long begin = start->GetInt64();
        const long long length = duration->GetInt64();
        if (length <= 0)
          continue;

        if (begin <= now && now < begin + length)
          current = &item;
        if (last == nullptr || begin > lastStart)
        {
          last = &item;
          lastStart = begin;
        }
      }

      const cctv::json::Value* chosen = current != nullptr ? current : last;
      if (chosen == nullptr)
      {
        error = "Yunnan has no programme to build a live window from";
        return false;
      }

      const long long begin = chosen->Find("start")->GetInt64();
      const long long length = chosen->Find("duration")->GetInt64();
      const std::string issuedText =
          issued->IsString() ? issued->GetString() : std::to_string(issued->GetInt64());
      url = "https://tvlive.yntv.cn/live/" + std::string(channel.key) + "/playlist_dvr_range-" +
            std::to_string(begin) + "-" + std::to_string(length) + ".m3u8?wsSecret=" +
            token->GetString() + "&wsTime=" + issuedText;
      break;
    }

    // 深圳: the player signs a key request with md5(time + id + salt), decodes
    // the returned directory name, then signs the playlist path with a second
    // fixed salt. `t` is the expiry as lowercase hex seconds (now + 2 h).
    case Site::Shenzhen:
    {
      const long long now = static_cast<long long>(std::time(nullptr));
      const std::string token =
          ysp::Md5Hex(std::to_string(now) + channel.key + "cutvLiveStream|Dream2017");
      const std::string keyUrl = "https://hls-api.sztv.com.cn/getCutvHlsLiveKey?t=" +
                                 std::to_string(now) +
                                 "&id=" + cctv::PercentEncode(channel.key) + "&token=" + token +
                                 "&at=1";

      std::string body;
      if (!FetchBody(keyUrl, JsonHeaders("https://www.sztv.com.cn/"), m_timeoutSeconds, body, error))
        return false;

      const std::string streamKey = ShenzhenStreamKey(body, error);
      if (streamKey.empty())
        return false;

      const std::string rate =
          channel.rate != nullptr && channel.rate[0] != '\0' ? channel.rate : "500";
      const std::string path =
          "/" + std::string(channel.key) + "/" + rate + "/" + streamKey + ".m3u8";
      const std::string expiry = LowerHex(now + 7200);
      const std::string sign =
          ysp::Md5Hex("ejow6p6p6hmrm9g96beh2knecdq5kyw9bp0zxyg7" + path + expiry);
      url = "https://sztv-live.sztv.com.cn" + path + "?sign=" + sign + "&t=" + expiry;
      break;
    }

    case Site::Henan:
      if (!ResolveHenan(channel, m_timeoutSeconds, url, error))
        return false;
      break;

    case Site::Shanghai:
      if (!ResolveShanghai(channel, m_timeoutSeconds, url, error))
        return false;
      break;

    case Site::Jiangsu:
      if (!ResolveJiangsu(channel, m_timeoutSeconds, url, error))
        return false;
      break;

    case Site::Shandong:
      if (!ResolveShandong(channel, m_timeoutSeconds, url, error))
        return false;
      break;

    case Site::Xinjiang:
      if (!ResolveXinjiang(channel, m_timeoutSeconds, url, error))
        return false;
      break;
  }

  if (url.empty())
  {
    if (error.empty())
      error = "resolver returned an empty URL";
    LogError(std::string("cannot resolve ") + channel.name + ": " + error);
    return false;
  }

  return true;
}

bool LiveResolver::ResolveCatchup(const ChannelInfo& channel,
                                  long long start,
                                  long long end,
                                  std::string& url,
                                  std::string& error)
{
  error.clear();
  url.clear();

  if (start <= 0 || end <= start)
  {
    error = "invalid catch-up window";
    return false;
  }

  switch (channel.site)
  {
    case Site::Hainan:
      if (!ResolveHainanCatchup(channel, start, m_timeoutSeconds, url, error))
        return false;
      break;

    case Site::Yunnan:
    {
      // The web player calls getPb4 for the selected day-list programme and
      // plays the returned, already-signed chunks playlist. getRq's token only
      // signs the *current* programme: reusing it for another window makes the
      // child playlist return 403, so it cannot be used for catch-up.
      const std::string endpoint =
          "https://yntv-api.yntv.cn/index/jmd/getPb4?name=" +
          cctv::PercentEncode(channel.key) + "&start=" + std::to_string(start) +
          "&duration=" + std::to_string(end - start);
      cctv::json::Value root;
      if (!FetchJson(endpoint, "https://www.yntv.cn/", m_timeoutSeconds, root, error))
        return false;

      const cctv::json::Value* code = root.Find("code");
      const cctv::json::Value* address = root.Find("url");
      if (code == nullptr || address == nullptr || !address->IsString() ||
          address->GetString().empty())
      {
        error = "Yunnan replay response has no url";
        return false;
      }
      if (!(code->IsString() ? code->GetString() == "1" : code->GetInt64() == 1))
      {
        error = "Yunnan replay endpoint rejected the programme";
        return false;
      }

      url = Trim(address->GetString());
      break;
    }

    case Site::Shanghai:
      if (!ResolveShanghaiCatchup(channel, start, m_timeoutSeconds, url, error))
        return false;
      break;

    case Site::Jiangsu:
      if (!ResolveJiangsuCatchup(channel, start, end, m_timeoutSeconds, url, error))
        return false;
      break;

    case Site::Shandong:
      if (!ResolveShandongCatchup(channel, start, end, m_timeoutSeconds, url, error))
        return false;
      break;

    default:
      error = "catch-up is not supported for this source";
      return false;
  }

  if (url.empty())
  {
    if (error.empty())
      error = "catch-up resolver returned an empty URL";
    LogError(std::string("cannot resolve catch-up for ") + channel.name + ": " + error);
    return false;
  }

  return true;
}

bool ChannelHasCatchup(const ChannelInfo& channel)
{
  switch (channel.site)
  {
    case Site::Hainan:
      // The site does not record 三沙卫视; wbPlayUrl answers "不存在对应日期的
      // 收录内容" for it, so do not offer archive entries for that channel.
      return channel.key == nullptr || std::string(channel.key) != "STHaiNan_channel_ssws";
    case Site::Jiangsu:
      // The 4K CDN path has no timeshift copy (the signed URL returns 404).
      return channel.key == nullptr || std::string(channel.key) != "676";
    case Site::Yunnan:
    case Site::Shanghai:
      return true;
    case Site::Shandong:
      return channel.key != nullptr && std::string(channel.key) == "24581";
    default:
      return false;
  }
}

std::string PlaybackUrl(const std::string& url, Site site)
{
  // 内蒙古, 江西 and 云南 reject requests without their site Referer; 内蒙古
  // and 云南 also check it on every segment. 深圳 rejects Kodi's own User-Agent
  // with 403, so it needs the browser UA as well. The signed sources
  // (河南/上海/江苏/山东/新疆) also check the Referer, and 上海 additionally
  // binds its token to the Linux Chrome UA used for the API call.
  // The other provincial CDNs serve the playlist and segments without headers,
  // so they keep the plain URL.
  const char* referer = nullptr;
  const char* userAgent = kUserAgent;
  switch (site)
  {
    case Site::Neimenggu:
      referer = "https://www.nmtv.cn/";
      break;
    case Site::Jiangxi:
      referer = "https://www.jxntv.cn/";
      break;
    case Site::Yunnan:
      referer = "https://www.yntv.cn/";
      break;
    case Site::Shenzhen:
      referer = "https://www.sztv.com.cn/";
      break;
    case Site::Henan:
      referer = "https://www.hntv.tv/";
      break;
    case Site::Shanghai:
      referer = "https://live.kankanews.com/";
      userAgent = kShanghaiUa;
      break;
    case Site::Jiangsu:
      referer = "https://live.jstv.com/";
      break;
    case Site::Shandong:
      referer = "https://v.iqilu.com/";
      break;
    case Site::Xinjiang:
      referer = "https://www.xjtvs.com.cn/";
      break;
    default:
      return url;
  }

  return url + "|Referer=" + cctv::PercentEncode(referer) +
         "&User-Agent=" + cctv::PercentEncode(userAgent);
}

} // namespace prov
