#pragma once

#include <chrono>
#include <ctime>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace ysp
{

struct EpgProgram
{
  time_t start = 0;
  time_t end = 0;
  std::string title;
  std::string id; // programme id from the guide blob
};

// Fetches and caches one Beijing calendar day of EPG data for one channel.
//
// The upstream endpoint returns a protobuf blob per (pid, day); there is no
// multi-channel variant, so the cache is keyed by both. Today's guide expires
// after a configurable number of minutes, past days are kept for the session.
class EpgRepository
{
public:
  EpgRepository() = default;

  EpgRepository(const EpgRepository&) = delete;
  EpgRepository& operator=(const EpgRepository&) = delete;

  void SetTodayTtlMinutes(int minutes);
  void SetHttpTimeoutSeconds(int seconds);

  // Returns the programmes for `pid` on `day` (YYYYMMDD, Beijing time).
  // `ok` is false when the upstream request failed and no usable data exists.
  // Never throws.
  std::vector<EpgProgram> GetPrograms(const std::string& pid, int day, bool& ok);

private:
  struct Entry
  {
    bool fetchOk = false;
    std::chrono::steady_clock::time_point fetchedAt;
    std::vector<EpgProgram> programs;
  };

  bool IsFresh(const Entry& entry, int day) const;
  void PruneLocked();

  std::mutex m_mutex;
  std::mutex m_fetchMutex;
  std::map<std::string, Entry> m_entries;
  int m_todayTtlMinutes = 5;
  int m_timeoutSeconds = 12;
};

} // namespace ysp
