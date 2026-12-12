#pragma once

namespace webtv
{

// Returns the bundled logo file name (under resources/logos) for a channel
// uid, or nullptr when fanmingming/live has no matching logo. The assets are
// only used when the user selects the "built-in" logo mode for that source.
const char* FindBuiltinLogo(unsigned int uid);

} // namespace webtv
