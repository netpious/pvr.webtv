#include "log.h"

#include <cstdarg>
#include <cstdio>
#include <string>

#include <kodi/General.h>

namespace ysp
{
namespace
{

void Forward(ADDON_LOG level, const char* format, std::va_list arguments)
{
  char buffer[1024];
  std::vsnprintf(buffer, sizeof(buffer), format, arguments);
  kodi::Log(level, "%s", buffer);
}

} // namespace

void LogInfo(const char* format, ...)
{
  std::va_list arguments;
  va_start(arguments, format);
  Forward(ADDON_LOG_INFO, format, arguments);
  va_end(arguments);
}

void LogWarning(const char* format, ...)
{
  std::va_list arguments;
  va_start(arguments, format);
  Forward(ADDON_LOG_WARNING, format, arguments);
  va_end(arguments);
}

void LogError(const char* format, ...)
{
  std::va_list arguments;
  va_start(arguments, format);
  Forward(ADDON_LOG_ERROR, format, arguments);
  va_end(arguments);
}

} // namespace ysp
