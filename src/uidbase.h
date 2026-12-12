#pragma once

namespace webtv
{

// 央视频's channel table uses the ids 1..64 of its standalone add-on. Offset
// them by this base so every subscription source can share one Kodi channel
// list without colliding unique ids. The provincial sources use the per-site
// bases in prov/channels.h instead.
constexpr unsigned int kYangshipinUidBase = 100;

} // namespace webtv
