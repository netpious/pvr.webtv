#include "epg.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <exception>
#include <utility>
#include <vector>

#include "../http.h"
#include "../json.h"
#include "../timeutil.h"
#include "live.h"

namespace prov
{
namespace
{

constexpr const char* kUserAgent =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
    "Chrome/156.0.0.0 Safari/537.36";

time_t ParseBeijingDateTime(const std::string& value)
{
  int year = 0;
  int month = 0;
  int day = 0;
  int hour = 0;
  int minute = 0;
  int second = 0;
  if (std::sscanf(value.c_str(), "%d-%d-%d %d:%d:%d", &year, &month, &day, &hour, &minute, &second) !=
      6)
    return 0;

  std::tm tm{};
  tm.tm_year = year - 1900;
  tm.tm_mon = month - 1;
  tm.tm_mday = day;
  tm.tm_hour = hour;
  tm.tm_min = minute;
  tm.tm_sec = second;
  tm.tm_isdst = 0;
  return cctv::TimegmPortable(tm) - cctv::kBeijingOffsetSeconds;
}

void SortAndDedupe(std::vector<EpgProgram>& programs)
{
  std::sort(programs.begin(), programs.end(), [](const EpgProgram& left, const EpgProgram& right) {
    if (left.start != right.start)
      return left.start < right.start;
    return left.end < right.end;
  });

  programs.erase(std::unique(programs.begin(), programs.end(),
                             [](const EpgProgram& left, const EpgProgram& right) {
                               return left.start == right.start && left.end == right.end &&
                                      left.title == right.title;
                             }),
                 programs.end());
}

bool Fetch(const std::string& url,
           const std::string& referer,
           int timeoutSeconds,
           std::string& body,
           std::string& error)
{
  const std::vector<std::string> headers = {
      std::string("Referer: ") + referer,
      std::string("User-Agent: ") + kUserAgent,
      "Accept: application/json, text/plain, */*",
  };
  return cctv::HttpClient::Get(url, headers, timeoutSeconds, body, error);
}

std::string JsonArrayPayload(const std::string& body)
{
  const std::size_t first = body.find('[');
  const std::size_t last = body.rfind(']');
  if (first == std::string::npos || last == std::string::npos || last <= first)
    return {};
  return body.substr(first, last - first + 1);
}

bool FetchHainan(const ChannelInfo& channel,
                 int timeoutSeconds,
                 std::vector<EpgProgram>& out,
                 std::string& error)
{
  if (channel.epg == nullptr || channel.epg[0] == '\0')
    return false;

  const std::string url =
      "https://www.hnntv.cn/api/schedule/byDay?channelId=" + std::string(channel.epg);

  std::string body;
  if (!Fetch(url, "https://www.hnntv.cn/", timeoutSeconds, body, error))
  {
    error = "Hainan EPG for " + std::string(channel.name) + " failed: " + error;
    return false;
  }

  cctv::json::Value root;
  std::string parseError;
  if (!cctv::json::Parse(body, root, parseError))
  {
    error = "Hainan EPG JSON for " + std::string(channel.name) + ": " + parseError;
    return false;
  }

  const cctv::json::Value* days = root.Find("resultSet");
  if (!days || !days->IsArray())
  {
    error = "Hainan EPG for " + std::string(channel.name) + " has no resultSet";
    return false;
  }

  std::vector<EpgProgram> programs;
  for (const cctv::json::Value& day : days->GetArray())
  {
    const cctv::json::Value* schedules = day.Find("schedules");
    if (!schedules || !schedules->IsArray())
      continue;

    for (const cctv::json::Value& item : schedules->GetArray())
    {
      const cctv::json::Value* title = item.Find("showName");
      const cctv::json::Value* start = item.Find("startDatetime");
      const cctv::json::Value* end = item.Find("endDatetime");
      if (!title || !start || !end || !title->IsString() || !start->IsString() || !end->IsString())
        continue;

      EpgProgram program;
      program.start = ParseBeijingDateTime(start->GetString());
      program.end = ParseBeijingDateTime(end->GetString());
      program.title = title->GetString();
      if (program.start <= 0 || program.end <= program.start || program.title.empty())
        continue;
      programs.push_back(std::move(program));
    }
  }

  if (programs.empty())
  {
    error = "Hainan EPG for " + std::string(channel.name) + " is empty";
    return false;
  }

  SortAndDedupe(programs);
  out = std::move(programs);
  return true;
}

bool FetchShanxi(const ChannelInfo& channel,
                 int timeoutSeconds,
                 std::vector<EpgProgram>& out,
                 std::string& error)
{
  if (channel.epg == nullptr || channel.epg[0] == '\0')
    return false;

  const std::string url =
      "https://apphhplushttps.sxrtv.com/epg/SXTV" + std::string(channel.epg) + ".json";

  std::string body;
  if (!Fetch(url, "https://www.sxrtv.com/", timeoutSeconds, body, error))
  {
    error = "Shanxi EPG for " + std::string(channel.name) + " failed: " + error;
    return false;
  }

  const std::string payload = JsonArrayPayload(body);
  if (payload.empty())
  {
    error = "Shanxi EPG for " + std::string(channel.name) + " is not JSONP";
    return false;
  }

  cctv::json::Value root;
  std::string parseError;
  if (!cctv::json::Parse(payload, root, parseError))
  {
    error = "Shanxi EPG JSON for " + std::string(channel.name) + ": " + parseError;
    return false;
  }
  if (!root.IsArray())
  {
    error = "Shanxi EPG for " + std::string(channel.name) + " is not an array";
    return false;
  }

  std::vector<EpgProgram> programs;
  for (const cctv::json::Value& item : root.GetArray())
  {
    const cctv::json::Value* liveId = item.Find("liveid");
    if (!liveId || !liveId->IsString() || liveId->GetString() != channel.key)
      continue;

    const cctv::json::Value* title = item.Find("name");
    const cctv::json::Value* start = item.Find("start_time");
    const cctv::json::Value* end = item.Find("end_time");
    if (!title || !start || !end || !title->IsString() || !start->IsString() || !end->IsString())
      continue;

    EpgProgram program;
    program.start = ParseBeijingDateTime(start->GetString());
    program.end = ParseBeijingDateTime(end->GetString());
    program.title = title->GetString();
    if (program.start <= 0 || program.end <= program.start || program.title.empty())
      continue;
    programs.push_back(std::move(program));
  }

  if (programs.empty())
  {
    error = "Shanxi EPG for " + std::string(channel.name) + " has no programmes";
    return false;
  }

  SortAndDedupe(programs);
  out = std::move(programs);
  return true;
}

// Yunnan prefixes the programme name with its start time ("18:30    云南新闻联播").
std::string CleanYunnanTitle(const std::string& value)
{
  if (value.size() < 5 || std::isdigit(static_cast<unsigned char>(value[0])) == 0 ||
      std::isdigit(static_cast<unsigned char>(value[1])) == 0 || value[2] != ':' ||
      std::isdigit(static_cast<unsigned char>(value[3])) == 0 ||
      std::isdigit(static_cast<unsigned char>(value[4])) == 0)
  {
    return value;
  }

  std::size_t begin = 5;
  while (begin < value.size() &&
         (value[begin] == ' ' || value[begin] == '\t' || value[begin] == '\r' ||
          value[begin] == '\n'))
  {
    ++begin;
  }
  return begin < value.size() ? value.substr(begin) : value;
}

bool FetchYunnan(const ChannelInfo& channel,
                 int timeoutSeconds,
                 std::vector<EpgProgram>& out,
                 std::string& error)
{
  const std::string url =
      "https://yntv-api.yntv.cn/index/jmd/getRq?name=" + std::string(channel.key);

  std::string body;
  if (!Fetch(url, "https://www.yntv.cn/", timeoutSeconds, body, error))
  {
    error = "Yunnan EPG for " + std::string(channel.name) + " failed: " + error;
    return false;
  }

  cctv::json::Value root;
  std::string parseError;
  if (!cctv::json::Parse(body, root, parseError))
  {
    error = "Yunnan EPG JSON for " + std::string(channel.name) + ": " + parseError;
    return false;
  }

  const cctv::json::Value* jmd = root.Find("jmd");
  if (jmd == nullptr || !jmd->IsArray())
  {
    error = "Yunnan EPG for " + std::string(channel.name) + " has no jmd array";
    return false;
  }

  std::vector<EpgProgram> programs;
  for (const cctv::json::Value& item : jmd->GetArray())
  {
    const cctv::json::Value* title = item.Find("name");
    const cctv::json::Value* start = item.Find("start");
    const cctv::json::Value* duration = item.Find("duration");
    if (title == nullptr || start == nullptr || duration == nullptr || !title->IsString())
      continue;

    const long long begin = start->GetInt64();
    const long long length = duration->GetInt64();
    if (begin <= 0 || length <= 0)
      continue;

    EpgProgram program;
    program.start = static_cast<time_t>(begin);
    program.end = static_cast<time_t>(begin + length);
    program.title = CleanYunnanTitle(title->GetString());
    if (program.title.empty())
      continue;
    programs.push_back(std::move(program));
  }

  if (programs.empty())
  {
    error = "Yunnan EPG for " + std::string(channel.name) + " is empty";
    return false;
  }

  SortAndDedupe(programs);
  out = std::move(programs);
  return true;
}

std::string DashedDay(int day)
{
  char buffer[16];
  std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d", day / 10000, (day / 100) % 100,
                day % 100);
  return buffer;
}

int NextDay(int day)
{
  return cctv::DayFromTime(cctv::DayStartUtc(day) + 86400);
}

bool FetchXinjiang(const ChannelInfo& channel,
                   int timeoutSeconds,
                   std::vector<EpgProgram>& out,
                   std::string& error)
{
  if (channel.epg == nullptr || channel.epg[0] == '\0')
    return false;

  std::vector<EpgProgram> programs;
  std::string lastError;
  const int today = cctv::TodayDay();
  for (const int day : {today, NextDay(today)})
  {
    const std::string url = "https://slstapi.xjtvs.com.cn/api/TVLiveV100/TVGuideList?tvChannelId=" +
                            std::string(channel.epg) + "&date=" + DashedDay(day) + "&json=true";

    std::string body;
    if (!Fetch(url, "https://www.xjtvs.com.cn/", timeoutSeconds, body, lastError))
      continue;

    cctv::json::Value root;
    std::string parseError;
    if (!cctv::json::Parse(body, root, parseError))
    {
      lastError = "Xinjiang EPG JSON: " + parseError;
      continue;
    }

    const cctv::json::Value* data = root.Find("data");
    if (data == nullptr || !data->IsArray())
      continue;

    for (const cctv::json::Value& item : data->GetArray())
    {
      const cctv::json::Value* title = item.Find("Name");
      const cctv::json::Value* date = item.Find("TVDate");
      const cctv::json::Value* start = item.Find("StartTime");
      const cctv::json::Value* end = item.Find("EndTime");
      if (title == nullptr || date == nullptr || start == nullptr || end == nullptr ||
          !title->IsString() || !date->IsString() || !start->IsString() || !end->IsString())
        continue;

      EpgProgram program;
      program.start = ParseBeijingDateTime(date->GetString() + " " + start->GetString() + ":00");
      program.end = ParseBeijingDateTime(date->GetString() + " " + end->GetString() + ":00");
      program.title = title->GetString();
      while (!program.title.empty() &&
             (program.title.back() == ' ' || program.title.back() == '\t'))
        program.title.pop_back();
      if (program.start <= 0 || program.end <= program.start || program.title.empty())
        continue;
      programs.push_back(std::move(program));
    }
  }

  if (programs.empty())
  {
    error = "Xinjiang EPG for " + std::string(channel.name) + " is empty: " + lastError;
    return false;
  }

  SortAndDedupe(programs);
  out = std::move(programs);
  return true;
}

bool FetchShanghai(const ChannelInfo& channel,
                   int timeoutSeconds,
                   std::vector<EpgProgram>& out,
                   std::string& error)
{
  if (channel.epg == nullptr || channel.epg[0] == '\0')
    return false;

  std::vector<EpgProgram> programs;
  std::string lastError;
  const int today = cctv::TodayDay();
  for (const int day : {today, NextDay(today)})
  {
    cctv::json::Value root;
    if (!ShanghaiApiGet("/content/pc/tv/programs",
                        {{"channel_id", channel.epg}, {"date", DashedDay(day)}}, timeoutSeconds,
                        root, lastError))
      continue;

    const cctv::json::Value* result = root.Find("result");
    const cctv::json::Value* list = result != nullptr ? result->Find("programs") : nullptr;
    if (list == nullptr || !list->IsArray())
      continue;

    for (const cctv::json::Value& item : list->GetArray())
    {
      const cctv::json::Value* title = item.Find("name");
      const cctv::json::Value* start = item.Find("start_time");
      const cctv::json::Value* end = item.Find("end_time");
      if (title == nullptr || start == nullptr || end == nullptr || !title->IsString())
        continue;

      EpgProgram program;
      program.start = static_cast<time_t>(start->GetInt64());
      program.end = static_cast<time_t>(end->GetInt64());
      program.title = title->GetString();
      if (program.start <= 0 || program.end <= program.start || program.title.empty())
        continue;
      programs.push_back(std::move(program));
    }
  }

  if (programs.empty())
  {
    error = "Shanghai EPG for " + std::string(channel.name) + " is empty: " + lastError;
    return false;
  }

  SortAndDedupe(programs);
  out = std::move(programs);
  return true;
}

bool FetchJiangsu(const ChannelInfo& channel,
                  int timeoutSeconds,
                  std::vector<EpgProgram>& out,
                  std::string& error)
{
  if (channel.epg == nullptr || channel.epg[0] == '\0')
    return false;

  std::string token;
  if (!JiangsuAccessToken(timeoutSeconds, token, error))
  {
    error = "Jiangsu EPG token for " + std::string(channel.name) + ": " + error;
    return false;
  }

  const std::string url = "https://live-lizhi.jstv.com/api/Channel/Epg?channelId=" +
                          std::string(channel.epg) + "&days=6&isNeedTomorrow=0";
  const std::vector<std::string> headers = {
      "Referer: https://live.jstv.com/",
      std::string("User-Agent: ") + kUserAgent,
      "Accept: application/json, text/plain, */*",
      "Authorization: Bearer " + token,
  };

  std::string body;
  if (!cctv::HttpClient::Get(url, headers, timeoutSeconds, body, error))
  {
    error = "Jiangsu EPG for " + std::string(channel.name) + " failed: " + error;
    return false;
  }

  cctv::json::Value root;
  std::string parseError;
  if (!cctv::json::Parse(body, root, parseError))
  {
    error = "Jiangsu EPG JSON for " + std::string(channel.name) + ": " + parseError;
    return false;
  }

  const cctv::json::Value* data = root.Find("data");
  const cctv::json::Value* days = data != nullptr ? data->Find("epg") : nullptr;
  if (days == nullptr || !days->IsArray())
  {
    error = "Jiangsu EPG for " + std::string(channel.name) + " has no epg array";
    return false;
  }

  std::vector<EpgProgram> programs;
  for (const cctv::json::Value& day : days->GetArray())
  {
    const cctv::json::Value* list = day.Find("data");
    if (list == nullptr || !list->IsArray())
      continue;

    for (const cctv::json::Value& item : list->GetArray())
    {
      const cctv::json::Value* title = item.Find("programName");
      const cctv::json::Value* start = item.Find("startTime");
      const cctv::json::Value* end = item.Find("endTime");
      if (title == nullptr || start == nullptr || end == nullptr || !title->IsString() ||
          !start->IsString() || !end->IsString())
        continue;

      EpgProgram program;
      program.start = ParseBeijingDateTime(start->GetString());
      program.end = ParseBeijingDateTime(end->GetString());
      program.title = title->GetString();
      if (program.start <= 0 || program.end <= program.start || program.title.empty())
        continue;
      programs.push_back(std::move(program));
    }
  }

  if (programs.empty())
  {
    error = "Jiangsu EPG for " + std::string(channel.name) + " is empty";
    return false;
  }

  SortAndDedupe(programs);
  out = std::move(programs);
  return true;
}

bool FetchShandong(const ChannelInfo& channel,
                   int timeoutSeconds,
                   std::vector<EpgProgram>& out,
                   std::string& error)
{
  if (channel.epg == nullptr || channel.epg[0] == '\0')
    return false;

  std::vector<EpgProgram> programs;
  std::string lastError;
  const int today = cctv::TodayDay();
  for (const int day : {today, NextDay(today)})
  {
    const std::string url = "https://sdxw.iqilu.com/v1/app/play/program/qilu?channelID=" +
                            std::string(channel.epg) + "&date=" + DashedDay(day);

    std::string body;
    if (!Fetch(url, "https://v.iqilu.com/", timeoutSeconds, body, lastError))
      continue;

    cctv::json::Value root;
    std::string parseError;
    if (!cctv::json::Parse(body, root, parseError))
    {
      lastError = "Shandong EPG JSON: " + parseError;
      continue;
    }

    const cctv::json::Value* data = root.Find("data");
    const cctv::json::Value* infos = data != nullptr ? data->Find("infos") : nullptr;
    if (infos == nullptr || !infos->IsArray())
      continue;

    for (const cctv::json::Value& item : infos->GetArray())
    {
      const cctv::json::Value* title = item.Find("name");
      const cctv::json::Value* start = item.Find("begintime");
      const cctv::json::Value* end = item.Find("endtime");
      if (title == nullptr || start == nullptr || end == nullptr || !title->IsString())
        continue;

      EpgProgram program;
      program.start = static_cast<time_t>(start->GetInt64());
      program.end = static_cast<time_t>(end->GetInt64());
      program.title = title->GetString();
      while (!program.title.empty() &&
             (program.title.back() == ' ' || program.title.back() == '\t'))
        program.title.pop_back();
      if (program.start <= 0 || program.end <= program.start || program.title.empty())
        continue;
      programs.push_back(std::move(program));
    }
  }

  if (programs.empty())
  {
    error = "Shandong EPG for " + std::string(channel.name) + " is empty: " + lastError;
    return false;
  }

  SortAndDedupe(programs);
  out = std::move(programs);
  return true;
}

} // namespace

void EpgRepository::SetTodayTtlMinutes(int minutes)
{
  m_ttlMinutes.store(std::max(1, minutes));
}

void EpgRepository::SetHttpTimeoutSeconds(int seconds)
{
  m_timeoutSeconds.store(std::max(3, seconds));
}

bool EpgRepository::Fetch(const ChannelInfo& channel,
                          std::vector<EpgProgram>& out,
                          std::string& error)
{
  switch (channel.site)
  {
    case Site::Hainan:
      return FetchHainan(channel, m_timeoutSeconds.load(), out, error);
    case Site::Shanxi:
      return FetchShanxi(channel, m_timeoutSeconds.load(), out, error);
    case Site::Yunnan:
      return FetchYunnan(channel, m_timeoutSeconds.load(), out, error);
    case Site::Xinjiang:
      return FetchXinjiang(channel, m_timeoutSeconds.load(), out, error);
    case Site::Shanghai:
      return FetchShanghai(channel, m_timeoutSeconds.load(), out, error);
    case Site::Jiangsu:
      return FetchJiangsu(channel, m_timeoutSeconds.load(), out, error);
    case Site::Shandong:
      return FetchShandong(channel, m_timeoutSeconds.load(), out, error);
    default:
      error = std::string("no EPG for ") + channel.name;
      return false;
  }
}

std::vector<EpgProgram> EpgRepository::GetPrograms(const ChannelInfo& channel, int day, bool& ok)
{
  ok = false;

  // Fujian, Chongqing and Guizhou publish no programme guide, and Shanxi's
  // sixth channel has no EPG file. Kodi still asks for every channel, so do
  // not treat that as a failure (or log it) every few minutes.
  if (channel.epg == nullptr || channel.epg[0] == '\0')
    return {};

  const unsigned int uid = GlobalUid(channel);
  const auto now = std::chrono::steady_clock::now();
  {
    std::lock_guard<std::mutex> guard(m_mutex);
    const auto it = m_cache.find(uid);
    if (it != m_cache.end() &&
        now - it->second.fetchedAt < std::chrono::minutes(m_ttlMinutes.load()))
    {
      ok = it->second.fetchOk;
      std::vector<EpgProgram> result;
      for (const EpgProgram& program : it->second.programs)
      {
        if (cctv::DayFromTime(program.start) == day)
          result.push_back(program);
      }
      return result;
    }
  }

  Entry entry;
  entry.fetchedAt = std::chrono::steady_clock::now();
  std::string fetchError;
  try
  {
    entry.fetchOk = Fetch(channel, entry.programs, fetchError);
    if (!entry.fetchOk && !fetchError.empty())
      LogMessage(fetchError);
  }
  catch (const std::exception& e)
  {
    LogMessage("EPG fetch for " + std::string(channel.name) + " threw: " + e.what());
    entry.fetchOk = false;
    entry.programs.clear();
  }
  catch (...)
  {
    LogMessage("EPG fetch for " + std::string(channel.name) + " threw an unknown exception");
    entry.fetchOk = false;
    entry.programs.clear();
  }

  std::vector<EpgProgram> result;
  {
    std::lock_guard<std::mutex> guard(m_mutex);
    m_cache[uid] = entry;
    ok = entry.fetchOk;
    for (const EpgProgram& program : entry.programs)
    {
      if (cctv::DayFromTime(program.start) == day)
        result.push_back(program);
    }
  }
  return result;
}

} // namespace prov
