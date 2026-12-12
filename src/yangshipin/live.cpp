#include "live.h"

#include "http.h"
#include "json.h"
#include "md5.h"
#include "signing.h"
#include "url.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <ctime>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "log.h"

namespace ysp
{
namespace
{

// The player API (player-api.yangshipin.cn) rejects requests unless the site's
// device cookies are attached. Only these four plus `guid` matter; the rest of
// a browser cookie jar is irrelevant.
constexpr const char* kDeviceCookies =
    "versionCode=999999; vplatform=109; platformVersion=Chrome; deviceModel=152";

constexpr const char* kSiteReferer = "https://yangshipin.cn/";
constexpr const char* kSiteOrigin = "https://yangshipin.cn";

// The CDN key stays valid for vkey_renew_interval (14400 s). Refresh early so
// a long playback never trips over an expiry.
constexpr int kCacheSeconds = 3 * 3600;

std::string CookieHeader(const std::string& guid)
{
  return "guid=" + guid + "; " + kDeviceCookies;
}

// The site's player bundle builds the SDK digest from the body keys sorted with
// JavaScript's localeCompare (case-insensitive primary weights), which is not
// the byte order used for the other signatures. The field set is fixed, so the
// resulting order is spelled out instead of reimplementing ICU collation.
const char* const kSdkBodyOrder[] = {
    "adjust", "app_version", "appVer", "channel", "cKey",      "cmd",
    "cnlid",  "defn",        "devid",  "dtype",   "encryptVer", "guid",
    "livepid", "otype",      "platform", "sphttps", "stream"};

std::string JsonString(const std::string& value)
{
  std::string out = "\"";
  for (const char character : value)
  {
    switch (character)
    {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (static_cast<unsigned char>(character) < 0x20)
        {
          static const char* kHex = "0123456789abcdef";
          const unsigned char byte = static_cast<unsigned char>(character);
          out += "\\u00";
          out.push_back(kHex[byte >> 4]);
          out.push_back(kHex[byte & 0x0f]);
        }
        else
        {
          out.push_back(character);
        }
        break;
    }
  }
  out.push_back('"');
  return out;
}

std::string NowSeconds()
{
  return std::to_string(static_cast<long long>(std::time(nullptr)));
}

std::string NowMilliseconds()
{
  return std::to_string(static_cast<long long>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::system_clock::now().time_since_epoch())
          .count()));
}

std::string BuildLiveBody(const std::string& cnlid,
                          const std::string& livePid,
                          const std::string& guid,
                          const std::string& cKey,
                          const std::string& randStr,
                          const std::string& signature)
{
  // Field order mirrors the request the site sends; only the values matter for
  // the signature, but keeping the layout byte-identical to the browser makes
  // debugging easier.
  std::string body;
  body.reserve(640);
  // cnlid/livepid MUST be JSON strings: the gateway answers 401 when they are
  // sent as bare numbers, even though both signatures are then still valid.
  body += "\"cnlid\":" + JsonString(cnlid);
  body += ",\"livepid\":" + JsonString(livePid);
  body += ",\"stream\":\"2\"";
  body += ",\"guid\":" + JsonString(guid);
  body += ",\"cKey\":" + JsonString(cKey);
  body += ",\"adjust\":1";
  body += ",\"sphttps\":\"1\"";
  body += ",\"platform\":" + JsonString(kPlatform);
  body += ",\"cmd\":\"2\"";
  body += ",\"encryptVer\":\"8.1\"";
  body += ",\"dtype\":\"1\"";
  body += ",\"devid\":\"devid\"";
  body += ",\"otype\":\"ojson\"";
  body += ",\"appVer\":" + JsonString(kAppVersion);
  body += ",\"app_version\":" + JsonString(kAppVersion);
  body += ",\"channel\":" + JsonString(kChannel);
  body += ",\"defn\":\"fhd\"";
  body += ",\"rand_str\":" + JsonString(randStr);
  body += ",\"signature\":" + JsonString(signature);
  return "{" + body + "}";
}

// Values the server signs, in the maps the two signature variants need.
void CollectLiveValues(const std::string& cnlid,
                       const std::string& livePid,
                       const std::string& guid,
                       const std::string& cKey,
                       const std::string& randStr,
                       std::map<std::string, std::string>& values)
{
  values["cnlid"] = cnlid;
  values["livepid"] = livePid;
  values["stream"] = "2";
  values["guid"] = guid;
  values["cKey"] = cKey;
  values["adjust"] = "1";
  values["sphttps"] = "1";
  values["platform"] = kPlatform;
  values["cmd"] = "2";
  values["encryptVer"] = "8.1";
  values["dtype"] = "1";
  values["devid"] = "devid";
  values["otype"] = "ojson";
  values["appVer"] = kAppVersion;
  values["app_version"] = kAppVersion;
  values["channel"] = kChannel;
  values["defn"] = "fhd";
  if (!randStr.empty())
    values["rand_str"] = randStr;
}

} // namespace

void LiveResolver::SetHttpTimeoutSeconds(int seconds)
{
  m_timeoutSeconds = seconds < 3 ? 3 : seconds;
}

std::string LiveResolver::Guid()
{
  std::lock_guard<std::mutex> lock(m_mutex);
  if (m_guid.empty())
  {
    m_guid = NewGuid();
    LogInfo( "pvr.webtv/ysp: using device id %s", m_guid.c_str());
  }
  return m_guid;
}

void LiveResolver::Invalidate(unsigned int uid)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  m_cache.erase(uid);
}

bool LiveResolver::Resolve(const ChannelInfo& channel, std::string& url, std::string& error)
{
  const std::string guid = Guid();

  {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_cache.find(channel.uid);
    if (it != m_cache.end() && std::chrono::steady_clock::now() < it->second.expires)
    {
      url = it->second.url;
      return true;
    }
  }

  std::string resolved;
  std::string failure;
  if (!ResolveUncached(channel, guid, resolved, failure))
  {
    error = failure;
    return false;
  }

  {
    std::lock_guard<std::mutex> lock(m_mutex);
    CacheEntry entry;
    entry.url = resolved;
    entry.expires = std::chrono::steady_clock::now() + std::chrono::seconds(kCacheSeconds);
    m_cache[channel.uid] = entry;
  }

  url = resolved;
  return true;
}

bool LiveResolver::ResolveUncached(const ChannelInfo& channel,
                                   const std::string& guid,
                                   std::string& url,
                                   std::string& error)
{
  const std::string cookie = CookieHeader(guid);
  const std::string livePid = channel.pid;
  const std::string cnlid = channel.cnlid;

  // 1. Openapi token, valid for five minutes. The endpoint needs a Referer,
  //    otherwise it answers {"code":-1,"message":"no valid"}.
  std::string tokenUrl = "https://h5access.yangshipin.cn/web/open/token?yspappid=";
  tokenUrl += kYspAppId;
  tokenUrl += "&guid=";
  tokenUrl += PercentEncode(guid);
  tokenUrl += "&vappid=";
  tokenUrl += kOpenapiAppId;
  tokenUrl += "&vsecret=";
  tokenUrl += kOpenapiSecret;
  tokenUrl += "&raw=1&version=v1&ts=";
  tokenUrl += NowMilliseconds();
  tokenUrl += "&rnd=";
  tokenUrl += RandomHex(16);

  std::string tokenBody;
  std::string failure;
  if (!HttpClient::Get(tokenUrl, {"Referer: " + std::string(kSiteReferer),
                                  "Cookie: " + cookie},
                       m_timeoutSeconds, tokenBody, failure))
  {
    error = "openapi token request failed: " + failure;
    return false;
  }

  json::Value tokenJson;
  std::string parseError;
  if (!json::Parse(tokenBody, tokenJson, parseError))
  {
    error = "openapi token: " + parseError;
    return false;
  }

  const json::Value* tokenData = tokenJson.Find("data");
  const json::Value* tokenValue = tokenData != nullptr ? tokenData->Find("token") : nullptr;
  const json::Value* tokenCode = tokenData != nullptr ? tokenData->Find("code") : nullptr;
  if (tokenValue == nullptr || !tokenValue->IsString() || tokenValue->GetString().empty() ||
      (tokenCode != nullptr && tokenCode->GetInt64() != 0))
  {
    error = "openapi token rejected: " + tokenBody.substr(0, 160);
    return false;
  }
  const std::string token = tokenValue->GetString();

  // 2. Player token. The body is serialised in insertion order and signed with
  //    the md5 of the byte-sorted key/value pairs plus the auth secret.
  const std::string authRandom = RandomToken(10);
  std::map<std::string, std::string> authValues = {
      {"appid", "ysp_pc"}, {"guid", guid}, {"pid", livePid}, {"rand_str", authRandom}};

  std::vector<std::pair<std::string, std::string>> authPairs;
  authPairs.reserve(authValues.size());
  for (const auto& item : authValues)
    authPairs.emplace_back(item.first, item.second);
  const std::string authSignature = Md5Hex(JoinKv(authPairs, AuthSecret()));

  std::string authBody = "pid=" + PercentEncode(livePid);
  authBody += "&guid=" + PercentEncode(guid);
  authBody += "&appid=ysp_pc";
  authBody += "&rand_str=" + PercentEncode(authRandom);
  authBody += "&signature=" + authSignature;

  std::string authResponse;
  if (!HttpClient::Post("https://player-api.yangshipin.cn/v1/player/auth",
                        {"Accept: application/json, text/plain, */*",
                         "Content-Type: application/x-www-form-urlencoded;charset=UTF-8",
                         "Origin: " + std::string(kSiteOrigin),
                         "Referer: " + std::string(kSiteReferer),
                         "User-Agent: " + std::string(kUserAgent),
                         "yspappid: " + std::string(kYspAppId),
                         "Cookie: " + cookie},
                        authBody, m_timeoutSeconds, authResponse, failure))
  {
    error = "player auth failed: " + failure;
    return false;
  }

  json::Value authJson;
  if (!json::Parse(authResponse, authJson, parseError))
  {
    error = "player auth: " + parseError;
    return false;
  }

  const json::Value* authData = authJson.Find("data");
  const json::Value* authCode = authJson.Find("code");
  const json::Value* playerToken = authData != nullptr ? authData->Find("token") : nullptr;
  const json::Value* authTs = authData != nullptr ? authData->Find("ts") : nullptr;
  if (playerToken == nullptr || !playerToken->IsString() ||
      (authCode != nullptr && authCode->GetInt64() != 0))
  {
    error = "player auth rejected: " + authResponse.substr(0, 160);
    return false;
  }

  const std::string playerTokenValue = playerToken->GetString();

  // `ts` is the server time the ticket is bound to. The API has returned it as
  // both a string and a number over time, so accept either.
  std::string ts = NowSeconds();
  if (authTs != nullptr)
  {
    if (authTs->IsString() && !authTs->GetString().empty())
      ts = authTs->GetString();
    else if (authTs->IsNumber())
      ts = std::to_string(authTs->GetInt64());
  }

  // 3. get_live_info. Two signatures are needed: a body digest signed with the
  //    openapi token (SDK layer) and the body signature shared with `auth`.
  const std::string cKey = MakeCKey(cnlid, guid, static_cast<long long>(std::time(nullptr)));
  const std::string randStr = RandomToken(10);

  std::map<std::string, std::string> values;
  CollectLiveValues(cnlid, livePid, guid, cKey, "", values);

  std::string sdkMaterial;
  for (const char* key : kSdkBodyOrder)
  {
    const auto found = values.find(key);
    if (found == values.end())
    {
      error = std::string("internal: missing live field ") + key;
      return false;
    }
    sdkMaterial += key;
    sdkMaterial.push_back('=');
    sdkMaterial += found->second;
    sdkMaterial.push_back('&');
  }
  if (!sdkMaterial.empty())
    sdkMaterial.pop_back(); // trailing '&' is not part of the digest

  const std::string sdkInput = Md5Hex(sdkMaterial);

  const std::string seqId = "1";
  const std::string requestId = "999999" + RandomToken(10) + NowMilliseconds();
  const std::string signatureInput = sdkInput + "-" + guid + "-" + seqId + "-" + requestId;
  const std::string sdkSign =
      MakeOpenapiSignature(guid, "yangshipin.cn", "https:", token, signatureInput) + "-" +
      signatureInput;

  std::map<std::string, std::string> signedValues;
  CollectLiveValues(cnlid, livePid, guid, cKey, randStr, signedValues);
  std::vector<std::pair<std::string, std::string>> signedPairs;
  signedPairs.reserve(signedValues.size());
  for (const auto& item : signedValues)
    signedPairs.emplace_back(item.first, item.second);
  const std::string bodySignature = Md5Hex(JoinKv(signedPairs, LiveSecret()));

  const std::string requestBody = BuildLiveBody(cnlid, livePid, guid, cKey, randStr, bodySignature);

  std::string liveResponse;
  if (!HttpClient::Post("https://player-api.yangshipin.cn/v1/player/get_live_info",
                        {"Accept: application/json, text/plain, */*",
                         "Content-Type: application/json;charset=UTF-8",
                         "Origin: " + std::string(kSiteOrigin),
                         "Referer: " + std::string(kSiteReferer),
                         "User-Agent: " + std::string(kUserAgent),
                         "yspappid: " + std::string(kYspAppId),
                         "yspPlayerToken: " + playerTokenValue,
                         "yspsdkinput: " + sdkInput,
                         "yspsdksign: " + sdkSign,
                         "seqId: " + seqId,
                         "request-id: " + requestId,
                         "yspticket: " + MakeYspTicket(livePid, ts, guid, kYspAppId),
                         "Cookie: " + cookie},
                        requestBody, m_timeoutSeconds, liveResponse, failure))
  {
    error = "get_live_info failed: " + failure;
    return false;
  }

  json::Value liveJson;
  if (!json::Parse(liveResponse, liveJson, parseError))
  {
    error = "get_live_info: " + parseError;
    return false;
  }

  const json::Value* liveData = liveJson.Find("data");
  const json::Value* liveCode = liveJson.Find("code");
  if (liveData == nullptr || (liveCode != nullptr && liveCode->GetInt64() != 0))
  {
    error = "get_live_info rejected: " + liveResponse.substr(0, 200);
    return false;
  }

  const json::Value* iret = liveData->Find("iretcode");
  if (iret != nullptr && iret->GetInt64() != 0)
  {
    const json::Value* info = liveData->Find("errinfo");
    error = "get_live_info error " + std::to_string(iret->GetInt64()) +
            (info != nullptr && info->IsString() ? ": " + info->GetString() : std::string());
    return false;
  }

  const json::Value* playUrl = liveData->Find("playurl");
  if (playUrl == nullptr || !playUrl->IsString() || playUrl->GetString().empty())
  {
    error = "get_live_info returned no playurl";
    return false;
  }

  // The playlist URL needs the signed `revoi` block appended. The site evals a
  // JS snippet from `chanll` first; in practice it is empty and `revoi` stays
  // blank, which the CDN accepts.
  std::string result = playUrl->GetString();
  result += "&revoi=";
  const json::Value* extended = liveData->Find("extended_param");
  if (extended != nullptr && extended->IsString())
    result += extended->GetString();

  LogInfo(
            "pvr.webtv/ysp: resolved %s (pid %s) in %s",
            channel.name, livePid.c_str(),
            playUrl->GetString().substr(0, 60).c_str());

  url = result;
  return true;
}

} // namespace ysp
