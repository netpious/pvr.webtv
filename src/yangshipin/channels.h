#pragma once

#include <cstddef>
#include <string>

namespace ysp
{

struct ChannelInfo
{
  unsigned int uid;  // stable Kodi unique id / channel number (1..64)
  const char* name;  // display name from the TV page
  const char* pid;   // livepid, e.g. "600001859" (auth + EPG use it)
  const char* cnlid; // stream id passed to get_live_info
  const char* icon;  // logo URL, may be empty
  const char* group; // "yangshi" (CCTV) or "weishi" (local stations)
};

extern const ChannelInfo kChannels[];
extern const std::size_t kChannelCount;

const ChannelInfo* FindChannelByUid(unsigned int uid);

} // namespace ysp
