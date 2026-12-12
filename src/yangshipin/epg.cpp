#include "epg.h"

#include "http.h"
#include "timeutil.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "log.h"

namespace ysp
{
namespace
{

constexpr std::size_t kMaxResponseBytes = 4 * 1024 * 1024;
constexpr std::size_t kMaxCacheEntries = 512;

// Minimal protobuf reader. The guide blob only uses varints and
// length-delimited fields, which keeps this at a few dozen lines.
class ProtoReader
{
public:
  ProtoReader(const std::uint8_t* data, std::size_t size) : m_data(data), m_size(size) {}

  bool Done() const { return m_pos >= m_size; }

  bool ReadVarint(std::uint64_t& value)
  {
    value = 0;
    int shift = 0;
    while (m_pos < m_size)
    {
      const std::uint8_t byte = m_data[m_pos++];
      value |= static_cast<std::uint64_t>(byte & 0x7f) << shift;
      if ((byte & 0x80) == 0)
        return true;
      shift += 7;
      if (shift > 63)
        return false;
    }
    return false;
  }

  bool Skip(std::uint32_t wireType)
  {
    switch (wireType)
    {
      case 0:
      {
        std::uint64_t ignored = 0;
        return ReadVarint(ignored);
      }
      case 1:
        return Advance(8);
      case 2:
      {
        std::uint64_t length = 0;
        return ReadVarint(length) && Advance(static_cast<std::size_t>(length));
      }
      case 5:
        return Advance(4);
      default:
        return false;
    }
  }

  bool ReadLengthDelimited(const std::uint8_t*& data, std::size_t& size)
  {
    std::uint64_t length = 0;
    if (!ReadVarint(length))
      return false;
    if (length > m_size - m_pos)
      return false;
    data = m_data + m_pos;
    size = static_cast<std::size_t>(length);
    m_pos += size;
    return true;
  }

private:
  bool Advance(std::size_t count)
  {
    if (count > m_size - m_pos)
      return false;
    m_pos += count;
    return true;
  }

  const std::uint8_t* m_data = nullptr;
  std::size_t m_size = 0;
  std::size_t m_pos = 0;
};

bool ParseProgram(const std::uint8_t* data, std::size_t size, EpgProgram& program)
{
  ProtoReader reader(data, size);
  bool haveStart = false;
  bool haveEnd = false;

  while (!reader.Done())
  {
    std::uint64_t key = 0;
    if (!reader.ReadVarint(key))
      return false;

    const std::uint32_t field = static_cast<std::uint32_t>(key >> 3);
    const std::uint32_t wire = static_cast<std::uint32_t>(key & 0x7);

    if (wire == 2 && (field == 1 || field == 2))
    {
      const std::uint8_t* value = nullptr;
      std::size_t length = 0;
      if (!reader.ReadLengthDelimited(value, length))
        return false;
      const std::string text(reinterpret_cast<const char*>(value), length);
      if (field == 1)
        program.id = text;
      else
        program.title = text;
    }
    else if (wire == 0 && (field == 3 || field == 4))
    {
      std::uint64_t value = 0;
      if (!reader.ReadVarint(value))
        return false;
      if (field == 3)
      {
        program.start = static_cast<time_t>(value);
        haveStart = true;
      }
      else
      {
        program.end = static_cast<time_t>(value);
        haveEnd = true;
      }
    }
    else if (!reader.Skip(wire))
    {
      return false;
    }
  }

  return haveStart && haveEnd && program.start > 0 && program.end > program.start &&
         !program.title.empty();
}

// Top level: field 1 = status code (200), field 2 = repeated programme.
bool ParseGuide(const std::string& body, std::vector<EpgProgram>& programs)
{
  const auto* data = reinterpret_cast<const std::uint8_t*>(body.data());
  ProtoReader reader(data, body.size());
  bool sawProgram = false;

  while (!reader.Done())
  {
    std::uint64_t key = 0;
    if (!reader.ReadVarint(key))
      return sawProgram;

    const std::uint32_t field = static_cast<std::uint32_t>(key >> 3);
    const std::uint32_t wire = static_cast<std::uint32_t>(key & 0x7);

    if (field == 2 && wire == 2)
    {
      const std::uint8_t* value = nullptr;
      std::size_t length = 0;
      if (!reader.ReadLengthDelimited(value, length))
        return sawProgram;

      EpgProgram program;
      if (ParseProgram(value, length, program))
      {
        programs.push_back(std::move(program));
        sawProgram = true;
      }
    }
    else if (!reader.Skip(wire))
    {
      return sawProgram;
    }
  }

  return sawProgram;
}

std::string CacheKey(const std::string& pid, int day)
{
  return pid + "/" + FormatDay(day);
}

bool FetchGuide(const std::string& pid, int day, int timeoutSeconds, std::vector<EpgProgram>& out)
{
  std::string url = "https://capi.yangshipin.cn/api/yspepg/program/";
  url += pid;
  url.push_back('/');
  url += FormatDay(day);

  std::string body;
  std::string error;
  if (!HttpClient::Get(url, {"Referer: https://yangshipin.cn/", "Accept: */*"}, timeoutSeconds,
                       body, error))
  {
    LogWarning( "pvr.webtv/ysp: EPG %s failed: %s", url.c_str(), error.c_str());
    return false;
  }

  if (body.size() > kMaxResponseBytes)
  {
    LogWarning( "pvr.webtv/ysp: EPG %s response too large", url.c_str());
    return false;
  }

  std::vector<EpgProgram> programs;
  if (!ParseGuide(body, programs) || programs.empty())
  {
    LogWarning( "pvr.webtv/ysp: EPG %s returned no programmes (%zu bytes)",
              url.c_str(), body.size());
    return false;
  }

  std::sort(programs.begin(), programs.end(),
            [](const EpgProgram& left, const EpgProgram& right) { return left.start < right.start; });

  out = std::move(programs);
  return true;
}

} // namespace

void EpgRepository::SetTodayTtlMinutes(int minutes)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  m_todayTtlMinutes = minutes < 1 ? 1 : minutes;
}

void EpgRepository::SetHttpTimeoutSeconds(int seconds)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  m_timeoutSeconds = seconds < 3 ? 3 : seconds;
}

bool EpgRepository::IsFresh(const Entry& entry, int day) const
{
  // Only today's guide changes while Kodi is running. Past days are final and
  // future days are still being filled in, so an hour is a fine bound.
  const int minutes = day == TodayDay() ? m_todayTtlMinutes : 60;
  return std::chrono::steady_clock::now() - entry.fetchedAt <
         std::chrono::minutes(minutes);
}

void EpgRepository::PruneLocked()
{
  while (m_entries.size() > kMaxCacheEntries)
  {
    auto oldest = m_entries.begin();
    for (auto it = m_entries.begin(); it != m_entries.end(); ++it)
    {
      if (it->second.fetchedAt < oldest->second.fetchedAt)
        oldest = it;
    }
    m_entries.erase(oldest);
  }
}

std::vector<EpgProgram> EpgRepository::GetPrograms(const std::string& pid, int day, bool& ok)
{
  const std::string key = CacheKey(pid, day);
  int timeoutSeconds = 12;

  {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_entries.find(key);
    if (it != m_entries.end() && IsFresh(it->second, day))
    {
      ok = it->second.fetchOk;
      return it->second.programs;
    }
    timeoutSeconds = m_timeoutSeconds;
  }

  // Serialise fetches: Kodi asks channel by channel, and one guide blob per
  // channel keeps the upstream happy.
  std::lock_guard<std::mutex> fetchLock(m_fetchMutex);

  {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_entries.find(key);
    if (it != m_entries.end() && IsFresh(it->second, day))
    {
      ok = it->second.fetchOk;
      return it->second.programs;
    }
  }

  std::vector<EpgProgram> programs;
  const bool fetched = FetchGuide(pid, day, timeoutSeconds, programs);

  Entry entry;
  entry.fetchOk = fetched;
  entry.fetchedAt = std::chrono::steady_clock::now();
  if (fetched)
    entry.programs = programs;

  {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_entries[key] = std::move(entry);
    PruneLocked();
  }

  ok = fetched;
  return programs;
}

} // namespace ysp
