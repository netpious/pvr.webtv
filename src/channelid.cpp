#include "channelid.h"

#include "channels.h"
#include "prov/channels.h"
#include "uidbase.h"
#include "yangshipin/channels.h"

#include <cstddef>
#include <cstdio>
#include <string>

namespace webtv
{

namespace
{

// The number in the id is the channel's own number inside its subscription, so
// there is no second numbering that could drift out of sync with the channel
// tables: 央视网 1..18, 央视频 1..64 and 1..N within each provincial site.
std::string MakeId(const char* prefix, unsigned int number)
{
  char digits[8];
  std::snprintf(digits, sizeof(digits), "%02u", number);
  return std::string(prefix) + digits;
}

const char* ProvincialPrefix(prov::Site site)
{
  switch (site)
  {
    case prov::Site::Hainan:
      return "hnntv";
    case prov::Site::Fujian:
      return "fjtv";
    case prov::Site::Chongqing:
      return "cqtv";
    case prov::Site::Guizhou:
      return "gztv";
    case prov::Site::Shanxi:
      return "sxrtv";
    case prov::Site::Neimenggu:
      return "nmtv";
    case prov::Site::Jilin:
      return "jltv";
    case prov::Site::Jiangxi:
      return "jxtv";
    case prov::Site::Yunnan:
      return "yntv";
    case prov::Site::Shenzhen:
      return "sztv";
    case prov::Site::Henan:
      return "hntv";
    case prov::Site::Shanghai:
      return "smg";
    case prov::Site::Jiangsu:
      return "jstv";
    case prov::Site::Shandong:
      return "sdtv";
    case prov::Site::Xinjiang:
      return "xjtv";
  }
  return "";
}

} // namespace

std::string ChannelId(unsigned int uid)
{
  // 央视网: uid 1..18 is also the channel number.
  if (uid >= 1 && uid <= static_cast<unsigned int>(cctv::kChannelCount))
    return MakeId("cctv", uid);

  // 央视频: uid is the channel number plus the shared offset.
  if (uid > kYangshipinUidBase &&
      uid <= kYangshipinUidBase + static_cast<unsigned int>(ysp::kChannelCount))
  {
    return MakeId("cmg", uid - kYangshipinUidBase);
  }

  // Provincial sources: the table uid is 1..N inside its site.
  const prov::ChannelInfo* info = prov::FindByUid(uid);
  if (info == nullptr)
    return {};

  return MakeId(ProvincialPrefix(info->site), info->uid);
}

unsigned int UidForChannelId(const std::string& id)
{
  // Round-trip over the real channel tables instead of keeping a second table:
  // this stays in sync automatically and only the canonical spelling resolves
  // ("cctv01", never "cctv1").
  for (std::size_t i = 0; i < cctv::kChannelCount; ++i)
  {
    const unsigned int uid = cctv::kChannels[i].uid;
    if (ChannelId(uid) == id)
      return uid;
  }

  for (std::size_t i = 0; i < ysp::kChannelCount; ++i)
  {
    const unsigned int uid = kYangshipinUidBase + ysp::kChannels[i].uid;
    if (ChannelId(uid) == id)
      return uid;
  }

  for (std::size_t i = 0; i < prov::kChannelCount; ++i)
  {
    const unsigned int uid = prov::GlobalUid(prov::kChannels[i]);
    if (ChannelId(uid) == id)
      return uid;
  }

  return 0;
}

} // namespace webtv
