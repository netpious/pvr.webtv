#pragma once

#include <chrono>
#include <ctime>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace xmltv
{

// One XMLTV programme. `start`/`end` are Unix seconds in UTC.
struct Program
{
  time_t start = 0;
  time_t end = 0;
  std::string title;
  std::string description;
};

// Downloads and parses an XMLTV document once per URL and matches its
// <channel> entries to the add-on's channel names. The guide is cached because
// Kodi asks for one channel at a time: without the cache every channel would
// download the same multi-megabyte file.
class Repository
{
public:
  using Logger = void(*)(const std::string&);

  Repository() = default;
  Repository(const Repository&) = delete;
  Repository& operator=(const Repository&) = delete;

  void SetLogger(Logger logger) { m_logger = logger; }
  void SetHttpTimeoutSeconds(int seconds) { m_timeoutSeconds = seconds; }
  void SetTtlMinutes(int minutes) { m_ttlMinutes = minutes; }

  // Returns every programme for the guide channel whose display-name best
  // matches `channelName`. `ok` is false on download/parse failure or when no
  // channel matches; the caller should then show no guide for that channel.
  bool GetPrograms(const std::string& url,
                   const std::string& channelName,
                   std::vector<Program>& out,
                   std::string& error);

private:
  struct GuideChannel
  {
    std::string id;
    std::vector<std::string> names;
  };

  struct RawProgram
  {
    std::string channelId;
    Program program;
  };

  struct Document
  {
    bool ok = false;
    std::chrono::steady_clock::time_point fetchedAt;
    std::string error;
    std::vector<GuideChannel> channels;
    std::vector<RawProgram> programs;
  };

  // Returns the cached document, downloading it when it is missing or stale.
  // Successful documents live for `m_ttlMinutes`; failures are remembered for
  // a short time so a dead URL is not re-downloaded for every channel.
  // `ok` is false when the download or parse failed.
  Document* GetDocument(const std::string& url, bool& ok, std::string& error);

  void LogMessage(const std::string& message) const
  {
    if (m_logger != nullptr)
      m_logger(message);
  }

  std::mutex m_mutex;
  std::map<std::string, Document> m_cache;
  Logger m_logger = nullptr;
  int m_ttlMinutes = 15;
  int m_timeoutSeconds = 30;
};

} // namespace xmltv
