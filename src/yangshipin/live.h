#pragma once

#include <chrono>
#include <map>
#include <mutex>
#include <string>

#include "channels.h"

namespace ysp
{

// Resolves a channel to a playable HLS URL.
//
// Yangshipin does not publish static stream URLs: every playback needs an
// openapi token, a player token and a signed `get_live_info` request (see
// signings.cpp). The whole chain takes three HTTP round trips, so results are
// cached per channel until shortly before the CDN key needs renewing.
class LiveResolver
{
public:
  LiveResolver() = default;

  LiveResolver(const LiveResolver&) = delete;
  LiveResolver& operator=(const LiveResolver&) = delete;

  void SetHttpTimeoutSeconds(int seconds);

  // Device id used in every signature. Generated once per process.
  std::string Guid();

  // Returns false on any failure and fills `error`. Never throws.
  bool Resolve(const ChannelInfo& channel, std::string& url, std::string& error);

  void Invalidate(unsigned int uid);

private:
  struct CacheEntry
  {
    std::string url;
    std::chrono::steady_clock::time_point expires;
  };

  bool ResolveUncached(const ChannelInfo& channel,
                       const std::string& guid,
                       std::string& url,
                       std::string& error);

  std::mutex m_mutex;
  std::map<unsigned int, CacheEntry> m_cache;
  std::string m_guid;
  int m_timeoutSeconds = 12;
};

} // namespace ysp
