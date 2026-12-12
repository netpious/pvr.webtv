#pragma once

#include <cstddef>

namespace prov
{

// The provincial broadcasters. Each site keeps its own small 1..N channel
// numbering; the add-on adds the per-site base so all subscriptions can share
// one Kodi channel list without unique-id clashes.
enum class Site
{
  Hainan,
  Fujian,
  Chongqing,
  Guizhou,
  Shanxi,
  Neimenggu,
  Jilin,
  Jiangxi,
  Yunnan,
  Shenzhen,
  Henan,
  Shanghai,
  Jiangsu,
  Shandong,
  Xinjiang,
};

constexpr unsigned int kHainanUidBase = 200;
constexpr unsigned int kFujianUidBase = 300;
constexpr unsigned int kChongqingUidBase = 400;
constexpr unsigned int kGuizhouUidBase = 500;
constexpr unsigned int kShanxiUidBase = 600;
constexpr unsigned int kNeimengguUidBase = 700;
constexpr unsigned int kJilinUidBase = 800;
constexpr unsigned int kJiangxiUidBase = 900;
constexpr unsigned int kYunnanUidBase = 1000;
constexpr unsigned int kShenzhenUidBase = 1100;
constexpr unsigned int kHenanUidBase = 1200;
constexpr unsigned int kShanghaiUidBase = 1300;
constexpr unsigned int kJiangsuUidBase = 1400;
constexpr unsigned int kShandongUidBase = 1500;
constexpr unsigned int kXinjiangUidBase = 1600;

// Number of entries in `Site`; keep in sync when adding a broadcaster.
constexpr std::size_t kSiteCount = 15;

struct ChannelInfo
{
  unsigned int uid;  // local uid, 1..N within the site
  Site site;
  const char* name;
  const char* key;   // site stream key: channelCode / channel_id / ls number / chNN / liveid
  const char* epg;   // Hainan channelId, Shanxi EPG file number; empty when the site has no EPG
  const char* rate;  // Shanxi stream rate; empty for the other sites
  const char* icon;  // may be empty
};

extern const ChannelInfo kChannels[];
extern const std::size_t kChannelCount;

// `uid` is the global id as used by Kodi (site base already added).
const ChannelInfo* FindByUid(unsigned int uid);

unsigned int SiteBase(Site site);
unsigned int GlobalUid(const ChannelInfo& channel);

} // namespace prov
