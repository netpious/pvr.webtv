#pragma once

#include <atomic>
#include <string>
#include <utility>
#include <vector>

#include "../json.h"
#include "channels.h"
#include "log.h"

namespace prov
{

// Resolves a provincial channel to a plain HLS URL.
//
// Hainan, Fujian, Chongqing and Guizhou publish the URL through a small JSON
// document (the CDN token inside it expires, so it is fetched per tune).
// Shanxi has no JSON: the player derives a day token from the channel id, which
// is reproduced in live.cpp.
class LiveResolver
{
public:
  LiveResolver() = default;

  LiveResolver(const LiveResolver&) = delete;
  LiveResolver& operator=(const LiveResolver&) = delete;

  void SetLogger(Logger logger) { m_logger = logger; }
  void SetHttpTimeoutSeconds(int seconds);

  // Returns false on any failure and fills `error`. Never throws.
  bool Resolve(const ChannelInfo& channel, std::string& url, std::string& error);

  // Resolves a replay URL for a programme that has already ended. Only the
  // sources with a verified replay endpoint are handled; ChannelHasCatchup()
  // is the cheap capability check used by the add-on.
  bool ResolveCatchup(const ChannelInfo& channel,
                      long long start,
                      long long end,
                      std::string& url,
                      std::string& error);

private:
  void LogError(const std::string& message) const
  {
    if (m_logger != nullptr)
      m_logger(message);
  }

  Logger m_logger = nullptr;
  std::atomic<int> m_timeoutSeconds{12};
};

// True when the site publishes a replay endpoint the resolver can call. 山东
// only exposes it for 山东卫视; the other channels have live streams only.
bool ChannelHasCatchup(const ChannelInfo& channel);

// Some provincial CDNs enforce hotlink protection on the playlist and on every
// segment. Kodi's stream URL accepts "|Name=Value" options and ffmpeg forwards
// them as HTTP headers to the HLS playlist and its child requests, so the raw
// CDN URL can be used without a loopback proxy. Sites that do not check the
// Referer are returned unchanged.
std::string PlaybackUrl(const std::string& url, Site site);

// Signed API helpers shared with the EPG repository: 上海 needs the double-MD5
// headers on every call, and 江苏 needs a fresh JWT for its guide endpoint.
bool ShanghaiApiGet(const std::string& path,
                    const std::vector<std::pair<std::string, std::string>>& params,
                    int timeoutSeconds,
                    cctv::json::Value& root,
                    std::string& error);

bool JiangsuAccessToken(int timeoutSeconds, std::string& token, std::string& error);

} // namespace prov
