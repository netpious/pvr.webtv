#include "xmltv.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <utility>

#include "../http.h"
#include "../timeutil.h"
#include "miniz.h"

namespace xmltv
{
namespace
{

constexpr std::size_t kMaxCachedDocuments = 4;
constexpr int kFailureTtlSeconds = 60;

std::string Trim(const std::string& value)
{
  std::size_t begin = 0;
  std::size_t end = value.size();
  while (begin < end && std::isspace(static_cast<unsigned char>(value[begin])) != 0)
    ++begin;
  while (end > begin && std::isspace(static_cast<unsigned char>(value[end - 1])) != 0)
    --end;
  return value.substr(begin, end - begin);
}

void ReplaceAll(std::string& value, const std::string& from, const std::string& to)
{
  if (from.empty())
    return;
  std::size_t position = 0;
  while ((position = value.find(from, position)) != std::string::npos)
  {
    value.replace(position, from.size(), to);
    position += to.size();
  }
}

// Reduces a channel name to the part that identifies the channel across
// providers: lowercase ASCII, no whitespace/punctuation and no trailing
// quality words. "CCTV-1 综合" and "CCTV1" both become "cctv1综合"/"cctv1",
// while "CCTV10" stays distinct from "CCTV1".
std::string NormalizeName(const std::string& value)
{
  std::string result = value;
  ReplaceAll(result, "＋", "+");
  for (const char* punctuation : {" ", "\t", "\r", "\n", "-", "_", "·", "•", "・", "（", "）",
                                  "(", ")", "[", "]", "【", "】", "/", "／"})
  {
    ReplaceAll(result, punctuation, "");
  }

  std::string lowered;
  lowered.reserve(result.size());
  for (const char c : result)
  {
    const unsigned char byte = static_cast<unsigned char>(c);
    lowered.push_back(byte >= 'A' && byte <= 'Z' ? static_cast<char>(byte - 'A' + 'a') : c);
  }

  // Only strip suffixes. "CCTV4K" must not become "cctv", and "新闻频道" should
  // still match "新闻".
  bool changed = true;
  while (changed)
  {
    changed = false;
    for (const char* suffix : {"广播电视台", "电视台", "频道", "超高清", "高清", "标清", "蓝光",
                               "hd"})
    {
      const std::size_t length = std::strlen(suffix);
      if (lowered.size() >= length &&
          lowered.compare(lowered.size() - length, length, suffix) == 0)
      {
        lowered.erase(lowered.size() - length);
        changed = true;
      }
    }
  }
  return lowered;
}

bool IsAsciiWord(char c)
{
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

// Finds `shorter` inside `longer` without treating "cctv1" as a match for
// "cctv10" (the next character is still alphanumeric).
bool ContainsToken(const std::string& longer, const std::string& shorter)
{
  if (shorter.empty())
    return false;

  std::size_t position = longer.find(shorter);
  while (position != std::string::npos)
  {
    const bool leftBoundary =
        position == 0 ||
        !(IsAsciiWord(longer[position - 1]) && IsAsciiWord(shorter.front()));
    const std::size_t end = position + shorter.size();
    const bool rightBoundary =
        end >= longer.size() || !(IsAsciiWord(longer[end]) && IsAsciiWord(shorter.back()));
    if (leftBoundary && rightBoundary)
      return true;
    position = longer.find(shorter, position + 1);
  }
  return false;
}

int MatchScore(const std::string& left, const std::string& right)
{
  if (left.empty() || right.empty())
    return 0;
  if (left == right)
    return 10000;
  if (!ContainsToken(left, right) && !ContainsToken(right, left))
    return 0;

  const std::size_t shorter = std::min(left.size(), right.size());
  const std::size_t longer = std::max(left.size(), right.size());
  return 1000 + static_cast<int>(shorter * 1000 / longer);
}

std::string XmlDecode(const std::string& value)
{
  std::string result;
  result.reserve(value.size());
  for (std::size_t i = 0; i < value.size();)
  {
    if (value[i] != '&')
    {
      result.push_back(value[i++]);
      continue;
    }

    const std::size_t semicolon = value.find(';', i + 1);
    if (semicolon == std::string::npos)
    {
      result.push_back(value[i++]);
      continue;
    }

    const std::string entity = value.substr(i + 1, semicolon - i - 1);
    if (entity == "amp")
      result.push_back('&');
    else if (entity == "lt")
      result.push_back('<');
    else if (entity == "gt")
      result.push_back('>');
    else if (entity == "quot")
      result.push_back('"');
    else if (entity == "apos")
      result.push_back('\'');
    else if (!entity.empty() && entity[0] == '#')
    {
      unsigned int code = 0;
      if (entity.size() > 2 && (entity[1] == 'x' || entity[1] == 'X'))
      {
        if (std::sscanf(entity.c_str() + 2, "%x", &code) != 1)
          code = 0;
      }
      else if (std::sscanf(entity.c_str() + 1, "%u", &code) != 1)
      {
        code = 0;
      }

      if (code < 0x80)
      {
        result.push_back(static_cast<char>(code));
      }
      else if (code < 0x800)
      {
        result.push_back(static_cast<char>(0xC0 | (code >> 6)));
        result.push_back(static_cast<char>(0x80 | (code & 0x3F)));
      }
      else if (code < 0x10000)
      {
        result.push_back(static_cast<char>(0xE0 | (code >> 12)));
        result.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
        result.push_back(static_cast<char>(0x80 | (code & 0x3F)));
      }
      else
      {
        result.push_back(static_cast<char>(0xF0 | (code >> 18)));
        result.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
        result.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
        result.push_back(static_cast<char>(0x80 | (code & 0x3F)));
      }
    }
    else
    {
      // Unknown entity: keep it verbatim instead of dropping data.
      result.append(value, i, semicolon - i + 1);
    }
    i = semicolon + 1;
  }
  return result;
}

bool IsTagStart(const std::string& xml, std::size_t position, const char* name)
{
  const std::size_t length = std::strlen(name);
  if (xml.compare(position, length, name) != 0)
    return false;

  const char next = position + length < xml.size() ? xml[position + length] : '\0';
  return next == '>' || next == ' ' || next == '\t' || next == '\r' || next == '\n' ||
         next == '/';
}

std::string ExtractAttribute(const std::string& tag, const char* name)
{
  const std::string key = std::string(name) + "=";
  std::size_t position = tag.find(key);
  while (position != std::string::npos)
  {
    const bool boundary = position == 0 || std::isspace(static_cast<unsigned char>(tag[position - 1])) != 0;
    if (boundary)
    {
      position += key.size();
      if (position < tag.size() && (tag[position] == '"' || tag[position] == '\''))
      {
        const char quote = tag[position++];
        const std::size_t end = tag.find(quote, position);
        if (end != std::string::npos)
          return XmlDecode(tag.substr(position, end - position));
      }
    }
    position = tag.find(key, position + key.size());
  }
  return {};
}

bool ExtractElementText(const std::string& block,
                        const char* name,
                        std::string& out,
                        std::size_t searchFrom,
                        std::size_t searchTo)
{
  const std::string open = std::string("<") + name;
  const std::string close = std::string("</") + name + ">";

  std::size_t position = block.find(open, searchFrom);
  while (position != std::string::npos && position < searchTo)
  {
    if (!IsTagStart(block, position, open.c_str()))
    {
      position = block.find(open, position + open.size());
      continue;
    }

    const std::size_t openEnd = block.find('>', position);
    if (openEnd == std::string::npos || openEnd >= searchTo)
      return false;

    // Self-closing <title/> has no text.
    if (openEnd > 0 && block[openEnd - 1] == '/')
      return false;

    const std::size_t closeStart = block.find(close, openEnd + 1);
    if (closeStart == std::string::npos || closeStart >= searchTo)
      return false;

    std::string text = block.substr(openEnd + 1, closeStart - openEnd - 1);
    // Handle <![CDATA[...]]> as well as plain text.
    const std::string cdataOpen = "<![CDATA[";
    const std::string cdataClose = "]]>";
    const std::size_t cdata = text.find(cdataOpen);
    if (cdata != std::string::npos)
    {
      const std::size_t cdataEnd = text.find(cdataClose, cdata + cdataOpen.size());
      if (cdataEnd != std::string::npos)
        text = text.substr(cdata + cdataOpen.size(), cdataEnd - cdata - cdataOpen.size());
    }
    out = Trim(XmlDecode(text));
    return true;
  }
  return false;
}

bool ParseXmltvTime(const std::string& text, time_t& out)
{
  int year = 0;
  int month = 0;
  int day = 0;
  int hour = 0;
  int minute = 0;
  int second = 0;
  if (std::sscanf(text.c_str(), "%4d%2d%2d%2d%2d%2d", &year, &month, &day, &hour, &minute,
                  &second) != 6)
  {
    return false;
  }
  if (month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 || minute > 59 || second > 60)
    return false;

  int offsetSeconds = 8 * 3600; // Chinese guides are usually +0800; assume it if absent.
  std::size_t timezone = text.find(' ');
  if (timezone == std::string::npos && text.size() > 14)
    timezone = 14;
  if (timezone != std::string::npos)
  {
    std::size_t signPosition = timezone;
    if (signPosition < text.size() && text[signPosition] == ' ')
      ++signPosition;
    if (signPosition + 5 <= text.size() &&
        (text[signPosition] == '+' || text[signPosition] == '-'))
    {
      int offsetHours = 0;
      int offsetMinutes = 0;
      if (std::sscanf(text.c_str() + signPosition + 1, "%2d%2d", &offsetHours, &offsetMinutes) ==
          2)
      {
        offsetSeconds = offsetHours * 3600 + offsetMinutes * 60;
        if (text[signPosition] == '-')
          offsetSeconds = -offsetSeconds;
      }
    }
  }

  std::tm tm{};
  tm.tm_year = year - 1900;
  tm.tm_mon = month - 1;
  tm.tm_mday = day;
  tm.tm_hour = hour;
  tm.tm_min = minute;
  tm.tm_sec = second;
  out = cctv::TimegmPortable(tm) - offsetSeconds;
  return true;
}

// gzip has a small variable-length header in front of a raw DEFLATE stream.
// WinHTTP and Kodi's VFS are asked for identity encoding, but a *.xml.gz URL
// still returns gzip bytes, so detect and inflate them here.
bool DecompressIfNeeded(std::string& body, std::string& error)
{
  if (body.size() < 2)
    return true;

  const unsigned char first = static_cast<unsigned char>(body[0]);
  const unsigned char second = static_cast<unsigned char>(body[1]);

  std::size_t offset = 0;
  int flags = 0;
  if (first == 0x1F && second == 0x8B)
  {
    if (body.size() < 10 || static_cast<unsigned char>(body[2]) != 8)
    {
      error = "unsupported gzip header";
      return false;
    }

    offset = 10;
    const unsigned char gzipFlags = static_cast<unsigned char>(body[3]);
    if ((gzipFlags & 0x04) != 0)
    {
      if (body.size() < offset + 2)
      {
        error = "truncated gzip extra field";
        return false;
      }
      const unsigned int extra =
          static_cast<unsigned char>(body[offset]) |
          (static_cast<unsigned int>(static_cast<unsigned char>(body[offset + 1])) << 8);
      offset += 2 + extra;
    }
    if ((gzipFlags & 0x08) != 0)
    {
      while (offset < body.size() && body[offset] != '\0')
        ++offset;
      ++offset;
    }
    if ((gzipFlags & 0x10) != 0)
    {
      while (offset < body.size() && body[offset] != '\0')
        ++offset;
      ++offset;
    }
    if ((gzipFlags & 0x02) != 0)
      offset += 2;

    if (offset >= body.size())
    {
      error = "truncated gzip body";
      return false;
    }
  }
  else if (first == 0x78)
  {
    // zlib wrapper (0x78 0x9C and friends).
    flags = TINFL_FLAG_PARSE_ZLIB_HEADER;
  }
  else
  {
    return true; // plain XML
  }

  std::size_t outputSize = 0;
  void* output = tinfl_decompress_mem_to_heap(body.data() + offset, body.size() - offset,
                                              &outputSize, flags);
  if (output == nullptr)
  {
    error = "cannot inflate compressed XMLTV";
    return false;
  }

  body.assign(static_cast<const char*>(output), outputSize);
  mz_free(output);
  return true;
}

void ParseDocument(const std::string& xml, std::vector<std::string>& channelIds,
                   std::vector<std::vector<std::string>>& channelNames,
                   std::vector<std::string>& programChannelIds,
                   std::vector<Program>& programs)
{
  std::size_t position = 0;
  while ((position = xml.find('<', position)) != std::string::npos)
  {
    if (xml.compare(position, 4, "<!--") == 0)
    {
      const std::size_t end = xml.find("-->", position + 4);
      position = end == std::string::npos ? xml.size() : end + 3;
      continue;
    }

    if (IsTagStart(xml, position, "<channel"))
    {
      const std::size_t openEnd = xml.find('>', position);
      const std::size_t blockEnd =
          openEnd == std::string::npos ? std::string::npos : xml.find("</channel>", openEnd + 1);
      if (openEnd == std::string::npos || blockEnd == std::string::npos)
        break;

      const std::string startTag = xml.substr(position, openEnd - position + 1);
      const std::string id = ExtractAttribute(startTag, "id");
      std::vector<std::string> names;
      std::size_t namePosition = openEnd + 1;
      while (namePosition < blockEnd)
      {
        const std::size_t nameOpen = xml.find("<display-name", namePosition);
        if (nameOpen == std::string::npos || nameOpen >= blockEnd)
          break;
        std::string name;
        if (ExtractElementText(xml, "display-name", name, nameOpen, blockEnd) && !name.empty())
          names.push_back(name);
        const std::size_t nameClose = xml.find("</display-name>", nameOpen);
        namePosition = nameClose == std::string::npos ? blockEnd : nameClose + 15;
      }

      if (!id.empty())
      {
        channelIds.push_back(id);
        channelNames.push_back(std::move(names));
      }
      position = blockEnd + 10;
      continue;
    }

    if (IsTagStart(xml, position, "<programme"))
    {
      const std::size_t openEnd = xml.find('>', position);
      const std::size_t blockEnd =
          openEnd == std::string::npos ? std::string::npos : xml.find("</programme>", openEnd + 1);
      if (openEnd == std::string::npos || blockEnd == std::string::npos)
        break;

      const std::string startTag = xml.substr(position, openEnd - position + 1);
      const std::string channelId = ExtractAttribute(startTag, "channel");
      Program program;
      if (!channelId.empty() && ParseXmltvTime(ExtractAttribute(startTag, "start"), program.start) &&
          ParseXmltvTime(ExtractAttribute(startTag, "stop"), program.end) &&
          program.end > program.start)
      {
        std::string title;
        if (ExtractElementText(xml, "title", title, openEnd + 1, blockEnd) && !title.empty())
          program.title = title;
        std::string description;
        if (ExtractElementText(xml, "desc", description, openEnd + 1, blockEnd))
          program.description = description;

        programChannelIds.push_back(channelId);
        programs.push_back(std::move(program));
      }
      position = blockEnd + 12;
      continue;
    }

    ++position;
  }
}

} // namespace

Repository::Document* Repository::GetDocument(const std::string& url,
                                              bool& ok,
                                              std::string& error)
{
  const auto now = std::chrono::steady_clock::now();
  auto cached = m_cache.find(url);
  if (cached != m_cache.end() && cached->second.ok &&
      now - cached->second.fetchedAt < std::chrono::minutes(m_ttlMinutes))
  {
    ok = true;
    return &cached->second;
  }

  if (cached == m_cache.end() && m_cache.size() >= kMaxCachedDocuments)
  {
    auto oldest = m_cache.begin();
    for (auto it = m_cache.begin(); it != m_cache.end(); ++it)
    {
      if (it->second.fetchedAt < oldest->second.fetchedAt)
        oldest = it;
    }
    m_cache.erase(oldest);
  }

  Document& document = m_cache[url];
  document.ok = false;
  document.fetchedAt = now;
  document.channels.clear();
  document.programs.clear();

  std::string body;
  std::string httpError;
  const std::vector<std::string> headers = {"Accept: application/xml, text/xml, */*"};
  if (!cctv::HttpClient::Get(url, headers, m_timeoutSeconds, body, httpError))
  {
    error = "cannot download XMLTV: " + httpError;
    LogMessage("pvr.webtv/xmltv: " + error + " (" + url + ")");
    return &document;
  }

  if (!DecompressIfNeeded(body, error))
  {
    LogMessage("pvr.webtv/xmltv: " + error + " (" + url + ")");
    return &document;
  }

  std::vector<std::string> channelIds;
  std::vector<std::vector<std::string>> channelNames;
  std::vector<std::string> programChannelIds;
  std::vector<Program> programs;
  ParseDocument(body, channelIds, channelNames, programChannelIds, programs);

  if (channelIds.empty() || programs.empty())
  {
    error = "XMLTV document has no channels or programmes";
    LogMessage("pvr.webtv/xmltv: " + error + " (" + url + ")");
    return &document;
  }

  document.channels.reserve(channelIds.size());
  for (std::size_t i = 0; i < channelIds.size(); ++i)
  {
    GuideChannel channel;
    channel.id = channelIds[i];
    channel.names = std::move(channelNames[i]);
    document.channels.push_back(std::move(channel));
  }

  document.programs.reserve(programs.size());
  for (std::size_t i = 0; i < programs.size(); ++i)
  {
    RawProgram program;
    program.channelId = std::move(programChannelIds[i]);
    program.program = std::move(programs[i]);
    document.programs.push_back(std::move(program));
  }

  document.ok = true;
  ok = true;
  LogMessage("pvr.webtv/xmltv: loaded " + std::to_string(document.channels.size()) + " channels, " +
             std::to_string(document.programs.size()) + " programmes from " + url);
  return &document;
}

bool Repository::GetPrograms(const std::string& url,
                             const std::string& channelName,
                             std::vector<Program>& out,
                             std::string& error)
{
  out.clear();
  if (url.empty())
  {
    error = "empty XMLTV URL";
    return false;
  }

  std::lock_guard<std::mutex> lock(m_mutex);
  bool ok = false;
  Document* document = GetDocument(url, ok, error);
  if (!ok || document == nullptr)
    return false;

  const std::string target = NormalizeName(channelName);
  int bestScore = 0;
  const GuideChannel* bestChannel = nullptr;
  for (const GuideChannel& channel : document->channels)
  {
    for (const std::string& name : channel.names)
    {
      const int score = MatchScore(NormalizeName(name), target);
      if (score > bestScore)
      {
        bestScore = score;
        bestChannel = &channel;
      }
    }
  }

  if (bestChannel == nullptr)
  {
    error = "no XMLTV channel matches \"" + channelName + "\"";
    LogMessage("pvr.webtv/xmltv: " + error);
    return false;
  }

  for (const RawProgram& program : document->programs)
  {
    if (program.channelId == bestChannel->id)
      out.push_back(program.program);
  }

  if (out.empty())
  {
    error = "XMLTV channel \"" + channelName + "\" has no programmes";
    LogMessage("pvr.webtv/xmltv: " + error);
    return false;
  }

  return true;
}

} // namespace xmltv
