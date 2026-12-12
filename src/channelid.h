#pragma once

#include <string>

namespace webtv
{

// Stable per-channel id used by later features (deep links, per-channel state).
// Format: "<source prefix><two or more digits>", e.g. "sztv01", "cmg64".
//
// The id is derived from the Kodi channel uid, which is already fixed per
// source: ranges are contiguous and new channels are appended at the end of
// their source table, so an id never changes once it has been published.
// Returns an empty string for an unknown uid.
std::string ChannelId(unsigned int uid);

// Reverse lookup for the same ids. Returns 0 when the id is unknown or is not
// written in its canonical form (so "cctv1" is rejected, only "cctv01").
unsigned int UidForChannelId(const std::string& id);

} // namespace webtv
