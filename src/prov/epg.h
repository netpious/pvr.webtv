#pragma once

#include <atomic>
#include <chrono>
#include <ctime>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "channels.h"
#include "log.h"

namespace prov
{

struct EpgProgram
{
  time_t start = 0;
  time_t end = 0;
  std::string title;
};

// Caches one channel's whole published schedule (Hainan returns a week in one
// response, Shanxi one file per channel) and filters it per Kodi day request.
class EpgRepository
{
public:
  EpgRepository() = default;

  EpgRepository(const EpgRepository&) = delete;
  EpgRepository& operator=(const EpgRepository&) = delete;

  void SetLogger(Logger logger) { m_logger = logger; }
  void SetTodayTtlMinutes(int minutes);
  void SetHttpTimeoutSeconds(int seconds);

  // Returns the programs for `day` (YYYYMMDD, Beijing time). `ok` is false when
  // the upstream request failed and no usable data exists. Never throws.
  std::vector<EpgProgram> GetPrograms(const ChannelInfo& channel, int day, bool& ok);

private:
  struct Entry
  {
    bool fetchOk = false;
    std::chrono::steady_clock::time_point fetchedAt;
    std::vector<EpgProgram> programs;
  };

  bool Fetch(const ChannelInfo& channel, std::vector<EpgProgram>& out, std::string& error);
  void LogMessage(const std::string& message) const
  {
    if (m_logger != nullptr)
      m_logger(message);
  }

  std::mutex m_mutex;
  std::map<unsigned int, Entry> m_cache;
  Logger m_logger = nullptr;
  std::atomic<int> m_ttlMinutes{5};
  std::atomic<int> m_timeoutSeconds{12};
};

} // namespace prov
