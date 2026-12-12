#pragma once

#include <string>

namespace prov
{

// The provincial sources must also build into the standalone resolver check
// (tests/prov_live_check.cpp), which has no Kodi instance. They therefore log
// through this callback, like the HLS proxies do, instead of calling kodi::Log
// directly.
using Logger = void (*)(const std::string& message);

} // namespace prov
