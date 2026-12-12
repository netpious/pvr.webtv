#pragma once

namespace ysp
{

// Thin logging facade. In the add-on these forward to kodi::Log; the standalone
// checks link their own implementation so the network code can be exercised
// without a Kodi host.
void LogInfo(const char* format, ...);
void LogWarning(const char* format, ...);
void LogError(const char* format, ...);

} // namespace ysp
