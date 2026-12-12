#include "addon.h"

#include "channelid.h"
#include "channels.h"
#include "logos.h"
#include "stream.h"
#include "timeutil.h"
#include "uidbase.h"
#include "yangshipin/timeutil.h"

#include <array>
#include <cstddef>
#include <ctime>
#include <unordered_set>

#include <kodi/General.h>

namespace
{

using webtv::kYangshipinUidBase;

constexpr const char* kHlsMimeType = "application/vnd.apple.mpegurl";

// Only the subscription toggles are user settings. These values are fixed.
constexpr int kCatchupDays = 7;
constexpr int kEpgCacheMinutes = 5;
constexpr int kHttpTimeoutSeconds = 12;

// XMLTV documents are much larger than the per-site JSON responses, so they
// get a longer timeout and a longer cache window.
constexpr int kXmltvCacheMinutes = 15;
constexpr int kXmltvTimeoutSeconds = 30;

enum class Source
{
  Cctv,
  Yangshipin,
  Provincial,
};

struct ChannelRef
{
  unsigned int uid;
  Source source;
  const cctv::ChannelInfo* cctvInfo;
  const ysp::ChannelInfo* yspInfo;
  const prov::ChannelInfo* provInfo;
};

// Setting keys are shared with the subscription toggles, so the per-source
// logo/EPG settings live next to their source without a second identifier.
const char* ProvHost(prov::Site site)
{
  switch (site)
  {
    case prov::Site::Hainan:
      return "www.hnntv.cn";
    case prov::Site::Fujian:
      return "live.fjtv.net";
    case prov::Site::Chongqing:
      return "www.cbg.cn";
    case prov::Site::Guizhou:
      return "www.gzstv.com";
    case prov::Site::Shanxi:
      return "www.sxrtv.com";
    case prov::Site::Neimenggu:
      return "www.nmtv.cn";
    case prov::Site::Jilin:
      return "www.jlntv.cn";
    case prov::Site::Jiangxi:
      return "www.jxntv.cn";
    case prov::Site::Yunnan:
      return "www.yntv.cn";
    case prov::Site::Shenzhen:
      return "www.sztv.com.cn";
    case prov::Site::Henan:
      return "www.hntv.tv";
    case prov::Site::Shanghai:
      return "live.kankanews.com";
    case prov::Site::Jiangsu:
      return "live.jstv.com";
    case prov::Site::Shandong:
      return "v.iqilu.com";
    case prov::Site::Xinjiang:
      return "www.xjtvs.com.cn";
  }
  return "";
}

struct EnabledSources
{
  bool cctv = false;
  bool yangshipin = false;
  std::array<bool, prov::kSiteCount> prov{};

  bool IsProv(prov::Site site) const { return prov[static_cast<std::size_t>(site)]; }
};

unsigned int MakeUniqueBroadcastId(int channelUid, time_t start)
{
  // Stable across requests and unique per channel. Kodi uses this value to
  // deduplicate EPG entries.
  return static_cast<unsigned int>(channelUid) * 1000000u +
         static_cast<unsigned int>(static_cast<long long>(start) % 1000000LL);
}

void ProxyLog(const std::string& message)
{
  kodi::Log(ADDON_LOG_INFO, "pvr.webtv proxy: %s", message.c_str());
}

void YangshipinProxyLog(const std::string& message)
{
  kodi::Log(ADDON_LOG_INFO, "pvr.webtv/ysp proxy: %s", message.c_str());
}

void ProvincialLog(const std::string& message)
{
  kodi::Log(ADDON_LOG_ERROR, "pvr.webtv/prov: %s", message.c_str());
}

// Builds the channel list in subscription order: 央视网 (it also offers
// catch-up), 央视频, then the provincial broadcasters in table order.
std::vector<ChannelRef> BuildChannels(const EnabledSources& enabled)
{
  std::vector<ChannelRef> channels;
  channels.reserve((enabled.cctv ? cctv::kChannelCount : 0) +
                   (enabled.yangshipin ? ysp::kChannelCount : 0) + prov::kChannelCount);

  if (enabled.cctv)
  {
    for (std::size_t i = 0; i < cctv::kChannelCount; ++i)
      channels.push_back({cctv::kChannels[i].uid, Source::Cctv, &cctv::kChannels[i], nullptr, nullptr});
  }

  if (enabled.yangshipin)
  {
    for (std::size_t i = 0; i < ysp::kChannelCount; ++i)
      channels.push_back({kYangshipinUidBase + ysp::kChannels[i].uid, Source::Yangshipin, nullptr,
                          &ysp::kChannels[i], nullptr});
  }

  for (std::size_t i = 0; i < prov::kChannelCount; ++i)
  {
    const prov::ChannelInfo& info = prov::kChannels[i];
    if (!enabled.IsProv(info.site))
      continue;
    channels.push_back({prov::GlobalUid(info), Source::Provincial, nullptr, nullptr, &info});
  }

  return channels;
}

} // namespace

CInstanceWebTV::CInstanceWebTV(const kodi::addon::IInstanceInfo& instance)
  : kodi::addon::CInstancePVRClient(instance)
{
  m_proxy.SetLogger(&ProxyLog);
  m_yspProxy.SetLogger(&YangshipinProxyLog);
  m_provLive.SetLogger(&ProvincialLog);
  m_provEpg.SetLogger(&ProvincialLog);
  m_xmltv.SetLogger(&ProvincialLog);
  m_xmltv.SetTtlMinutes(kXmltvCacheMinutes);
  m_xmltv.SetHttpTimeoutSeconds(kXmltvTimeoutSeconds);

  // The H5E live streams are still undecryptable, so CCTV stays off until the
  // upstream parameters are restored.
  if (GetInstanceSettingBoolean("source.tv.cctv.com", false))
    SetInstanceSettingBoolean("source.tv.cctv.com", false);

  kodi::Log(ADDON_LOG_INFO, "pvr.webtv: creating Web-tv PVR instance");
}

bool CInstanceWebTV::CctvSubscribed()
{
  return GetInstanceSettingBoolean("source.tv.cctv.com", false);
}

bool CInstanceWebTV::YangshipinSubscribed()
{
  return GetInstanceSettingBoolean("source.m.yangshipin.cn", true);
}

bool CInstanceWebTV::ProvSubscribed(prov::Site site)
{
  switch (site)
  {
    case prov::Site::Hainan:
      return GetInstanceSettingBoolean("source.www.hnntv.cn", true);
    case prov::Site::Fujian:
      return GetInstanceSettingBoolean("source.live.fjtv.net", true);
    case prov::Site::Chongqing:
      return GetInstanceSettingBoolean("source.www.cbg.cn", true);
    case prov::Site::Guizhou:
      return GetInstanceSettingBoolean("source.www.gzstv.com", true);
    case prov::Site::Shanxi:
      return GetInstanceSettingBoolean("source.www.sxrtv.com", true);
    case prov::Site::Neimenggu:
      return GetInstanceSettingBoolean("source.www.nmtv.cn", true);
    case prov::Site::Jilin:
      return GetInstanceSettingBoolean("source.www.jlntv.cn", true);
    case prov::Site::Jiangxi:
      return GetInstanceSettingBoolean("source.www.jxntv.cn", true);
    case prov::Site::Yunnan:
      return GetInstanceSettingBoolean("source.www.yntv.cn", true);
    case prov::Site::Shenzhen:
      return GetInstanceSettingBoolean("source.www.sztv.com.cn", true);
    case prov::Site::Henan:
      return GetInstanceSettingBoolean("source.www.hntv.tv", true);
    case prov::Site::Shanghai:
      return GetInstanceSettingBoolean("source.live.kankanews.com", true);
    case prov::Site::Jiangsu:
      return GetInstanceSettingBoolean("source.live.jstv.com", true);
    case prov::Site::Shandong:
      return GetInstanceSettingBoolean("source.v.iqilu.com", true);
    case prov::Site::Xinjiang:
      return GetInstanceSettingBoolean("source.www.xjtvs.com.cn", true);
  }
  return false;
}

int CInstanceWebTV::EpgCacheMinutes()
{
  return kEpgCacheMinutes;
}

int CInstanceWebTV::HttpTimeoutSeconds()
{
  return kHttpTimeoutSeconds;
}

bool CInstanceWebTV::BuiltinLogoEnabled()
{
  return GetInstanceSettingString("logo.mode", "builtin") == "builtin";
}

std::string CInstanceWebTV::RemoteEpgUrl(const std::string& host)
{
  if (GetInstanceSettingString("epg." + host, "default") != "remote")
    return {};
  return GetInstanceSettingString("epgurl." + host, "");
}

PVR_ERROR CInstanceWebTV::GetCapabilities(kodi::addon::PVRCapabilities& capabilities)
{
  capabilities.SetSupportsTV(true);
  capabilities.SetSupportsRadio(false);
  capabilities.SetSupportsEPG(true);
  capabilities.SetSupportsEPGEdl(false);

  capabilities.SetSupportsChannelGroups(false);
  capabilities.SetSupportsChannelScan(false);
  capabilities.SetSupportsChannelSettings(false);
  capabilities.SetSupportsProviders(false);

  capabilities.SetSupportsTimers(false);
  capabilities.SetSupportsRecordings(false);
  capabilities.SetSupportsRecordingsUndelete(false);
  capabilities.SetSupportsRecordingsDelete(false);

  capabilities.SetSupportsDescrambleInfo(false);
  capabilities.SetSupportsAsyncEPGTransfer(false);

  // Kodi opens the HLS URLs with ffmpeg; the add-on does not provide a stream
  // pipe. 央视网 and 央视频 hand Kodi a loopback proxy URL that decrypts
  // segments; the provincial streams are plain TS and are passed through.
  capabilities.SetHandlesInputStream(false);
  capabilities.SetHandlesDemuxing(false);

  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR CInstanceWebTV::GetBackendName(std::string& name)
{
  name = "Web-tv PVR";
  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR CInstanceWebTV::GetBackendVersion(std::string& version)
{
  version = "1.0.0";
  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR CInstanceWebTV::GetBackendHostname(std::string& hostname)
{
  hostname = "tv.cctv.com, m.yangshipin.cn, www.hnntv.cn, live.fjtv.net, www.cbg.cn, "
             "www.gzstv.com, www.sxrtv.com, www.nmtv.cn, www.jlntv.cn, www.jxntv.cn, "
             "www.yntv.cn, www.sztv.com.cn, www.hntv.tv, live.kankanews.com, "
             "live.jstv.com, v.iqilu.com, www.xjtvs.com.cn";
  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR CInstanceWebTV::GetConnectionString(std::string& connection)
{
  connection = "https://tv.cctv.com";
  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR CInstanceWebTV::GetChannelsAmount(int& amount)
{
  EnabledSources enabled;
  enabled.cctv = CctvSubscribed();
  enabled.yangshipin = YangshipinSubscribed();
  for (std::size_t i = 0; i < prov::kSiteCount; ++i)
    enabled.prov[i] = ProvSubscribed(static_cast<prov::Site>(i));

  amount = static_cast<int>(BuildChannels(enabled).size());
  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR CInstanceWebTV::GetChannels(bool radio, kodi::addon::PVRChannelsResultSet& results)
{
  if (radio)
    return PVR_ERROR_NO_ERROR;

  EnabledSources enabled;
  enabled.cctv = CctvSubscribed();
  enabled.yangshipin = YangshipinSubscribed();
  for (std::size_t i = 0; i < prov::kSiteCount; ++i)
    enabled.prov[i] = ProvSubscribed(static_cast<prov::Site>(i));

  unsigned int number = 1;
  for (const ChannelRef& ref : BuildChannels(enabled))
  {
    kodi::addon::PVRChannel channel;
    channel.SetUniqueId(ref.uid);
    channel.SetIsRadio(false);
    channel.SetChannelNumber(number++);
    channel.SetMimeType(kHlsMimeType);

    std::string icon;
    switch (ref.source)
    {
      case Source::Yangshipin:
        // 央视频 only offers the live edge, no catch-up.
        channel.SetChannelName(ref.yspInfo->name);
        channel.SetHasArchive(false);
        if (ref.yspInfo->icon != nullptr)
          icon = ref.yspInfo->icon;
        break;

      case Source::Provincial:
        // 海南, 云南, 上海, 江苏 and 山东卫视 publish a replay endpoint; the
        // other provincial sources only expose the live edge.
        channel.SetChannelName(ref.provInfo->name);
        channel.SetHasArchive(prov::ChannelHasCatchup(*ref.provInfo));
        if (ref.provInfo->icon != nullptr)
          icon = ref.provInfo->icon;
        break;

      case Source::Cctv:
        channel.SetChannelName(ref.cctvInfo->name);
        channel.SetHasArchive(true);
        if (ref.cctvInfo->icon != nullptr)
          icon = ref.cctvInfo->icon;
        break;
    }

    // Stable id for later features and for log correlation, e.g. "sztv01".
    // It is internal only: Kodi keeps using the numeric uid as unique id.
    kodi::Log(ADDON_LOG_DEBUG, "pvr.webtv: channel %s (%u) id=%s",
              channel.GetChannelName().c_str(), ref.uid, webtv::ChannelId(ref.uid).c_str());

    // Built-in logos come only from the bundled set, so an unmapped channel has
    // no icon at all. The source's own icon is used in default mode.
    if (BuiltinLogoEnabled())
    {
      const char* logo = webtv::FindBuiltinLogo(ref.uid);
      icon = logo != nullptr
                 ? kodi::addon::GetAddonPath(std::string("resources/logos/") + logo)
                 : std::string();
    }

    if (!icon.empty())
      channel.SetIconPath(icon);

    results.Add(channel);
  }

  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR CInstanceWebTV::GetChannelStreamProperties(
    const kodi::addon::PVRChannel& channel,
    std::vector<kodi::addon::PVRStreamProperty>& properties)
{
  const unsigned int uid = channel.GetUniqueId();

  if (uid >= prov::kHainanUidBase)
  {
    const prov::ChannelInfo* info = prov::FindByUid(uid);
    if (info == nullptr || !ProvSubscribed(info->site))
      return PVR_ERROR_INVALID_PARAMETERS;

    m_provLive.SetHttpTimeoutSeconds(HttpTimeoutSeconds());

    std::string upstream;
    std::string error;
    if (!m_provLive.Resolve(*info, upstream, error))
    {
      kodi::Log(ADDON_LOG_ERROR, "pvr.webtv: cannot resolve %s: %s", info->name, error.c_str());
      return PVR_ERROR_SERVER_ERROR;
    }

    properties.emplace_back(PVR_STREAM_PROPERTY_STREAMURL,
                            prov::PlaybackUrl(upstream, info->site));
    properties.emplace_back(PVR_STREAM_PROPERTY_MIMETYPE, kHlsMimeType);
    properties.emplace_back(PVR_STREAM_PROPERTY_ISREALTIMESTREAM, "true");
    return PVR_ERROR_NO_ERROR;
  }

  if (uid >= kYangshipinUidBase)
  {
    if (!YangshipinSubscribed())
      return PVR_ERROR_INVALID_PARAMETERS;

    const ysp::ChannelInfo* info = ysp::FindChannelByUid(uid - kYangshipinUidBase);
    if (info == nullptr)
      return PVR_ERROR_INVALID_PARAMETERS;

    m_yspLive.SetHttpTimeoutSeconds(HttpTimeoutSeconds());

    std::string upstream;
    std::string error;
    if (!m_yspLive.Resolve(*info, upstream, error))
    {
      kodi::Log(ADDON_LOG_ERROR, "pvr.webtv: cannot resolve 央视频 channel %s: %s", info->name,
                error.c_str());
      return PVR_ERROR_SERVER_ERROR;
    }

    // The signed playlist points at CMG-encrypted segments; decrypt them in the
    // loopback proxy. If the listener cannot start, keep the upstream URL so
    // the failure is visible in Kodi instead of being masked.
    std::string streamUrl;
    if (!m_yspProxy.MakeUrl(upstream, streamUrl))
      streamUrl = upstream;

    properties.emplace_back(PVR_STREAM_PROPERTY_STREAMURL, streamUrl);
    properties.emplace_back(PVR_STREAM_PROPERTY_MIMETYPE, kHlsMimeType);
    properties.emplace_back(PVR_STREAM_PROPERTY_ISREALTIMESTREAM, "true");
    return PVR_ERROR_NO_ERROR;
  }

  if (!CctvSubscribed())
    return PVR_ERROR_INVALID_PARAMETERS;

  const cctv::ChannelInfo* info = cctv::FindChannelByUid(uid);
  if (info == nullptr)
    return PVR_ERROR_INVALID_PARAMETERS;

  // The live streams are per-NAL H5E encrypted (see 06-H5E加密流与高清解密.md),
  // so hand Kodi a local proxy URL that decrypts each segment on the fly.
  std::string streamUrl;
  if (!m_proxy.MakeUrl(info->liveUrl, streamUrl))
    streamUrl = info->liveUrl;

  properties.emplace_back(PVR_STREAM_PROPERTY_STREAMURL, streamUrl);
  properties.emplace_back(PVR_STREAM_PROPERTY_MIMETYPE, kHlsMimeType);
  properties.emplace_back(PVR_STREAM_PROPERTY_ISREALTIMESTREAM, "true");

  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR CInstanceWebTV::GetEPGForChannel(int channelUid,
                                           time_t start,
                                           time_t end,
                                           kodi::addon::PVREPGTagsResultSet& results)
{
  if (start <= 0 || end <= start)
    return PVR_ERROR_NO_ERROR;

  const unsigned int uid = static_cast<unsigned int>(channelUid);

  // A per-source remote XMLTV guide takes precedence over the site's own EPG.
  // Returning true means the remote mode was selected, even when the download
  // failed, so the two sources are never mixed silently.
  auto addRemoteGuide = [&](const std::string& host, const std::string& channelName) -> bool
  {
    const std::string url = RemoteEpgUrl(host);
    if (url.empty())
      return false;

    std::vector<xmltv::Program> programs;
    std::string error;
    if (!m_xmltv.GetPrograms(url, channelName, programs, error))
    {
      kodi::Log(ADDON_LOG_ERROR, "pvr.webtv: remote EPG for %s failed: %s", channelName.c_str(),
                error.c_str());
      return true;
    }

    std::unordered_set<unsigned int> seen;
    for (const xmltv::Program& program : programs)
    {
      if (program.end <= start || program.start >= end)
        continue;

      const unsigned int uniqueId = MakeUniqueBroadcastId(channelUid, program.start);
      if (!seen.insert(uniqueId).second)
        continue;

      kodi::addon::PVREPGTag tag;
      tag.SetUniqueBroadcastId(uniqueId);
      tag.SetUniqueChannelId(uid);
      tag.SetTitle(program.title);
      tag.SetStartTime(program.start);
      tag.SetEndTime(program.end);
      if (!program.description.empty())
        tag.SetPlot(program.description);

      results.Add(tag);
    }
    return true;
  };

  if (uid >= prov::kHainanUidBase)
  {
    const prov::ChannelInfo* info = prov::FindByUid(uid);
    if (info == nullptr || !ProvSubscribed(info->site))
      return PVR_ERROR_NO_ERROR;

    if (addRemoteGuide(ProvHost(info->site), info->name))
      return PVR_ERROR_NO_ERROR;

    m_provEpg.SetTodayTtlMinutes(EpgCacheMinutes());
    m_provEpg.SetHttpTimeoutSeconds(HttpTimeoutSeconds());

    std::unordered_set<unsigned int> seen;
    const std::vector<int> days = cctv::DaysForRange(start, end);

    for (const int day : days)
    {
      bool ok = true;
      const std::vector<prov::EpgProgram> programs = m_provEpg.GetPrograms(*info, day, ok);
      if (!ok)
        continue; // upstream failure or no EPG for this site

      for (const prov::EpgProgram& program : programs)
      {
        if (program.end <= start || program.start >= end)
          continue;

        const unsigned int uniqueId = MakeUniqueBroadcastId(channelUid, program.start);
        if (!seen.insert(uniqueId).second)
          continue;

        kodi::addon::PVREPGTag tag;
        tag.SetUniqueBroadcastId(uniqueId);
        tag.SetUniqueChannelId(uid);
        tag.SetTitle(program.title);
        tag.SetStartTime(program.start);
        tag.SetEndTime(program.end);

        results.Add(tag);
      }
    }

    return PVR_ERROR_NO_ERROR;
  }

  if (uid >= kYangshipinUidBase)
  {
    if (!YangshipinSubscribed())
      return PVR_ERROR_NO_ERROR;

    const ysp::ChannelInfo* info = ysp::FindChannelByUid(uid - kYangshipinUidBase);
    if (info == nullptr)
      return PVR_ERROR_INVALID_PARAMETERS;

    if (addRemoteGuide("m.yangshipin.cn", info->name))
      return PVR_ERROR_NO_ERROR;

    m_yspEpg.SetTodayTtlMinutes(EpgCacheMinutes());
    m_yspEpg.SetHttpTimeoutSeconds(HttpTimeoutSeconds());

    std::unordered_set<unsigned int> seen;
    const std::vector<int> days = ysp::DaysForRange(start, end);

    for (const int day : days)
    {
      bool ok = true;
      const std::vector<ysp::EpgProgram> programs = m_yspEpg.GetPrograms(info->pid, day, ok);
      if (!ok)
        continue; // upstream failure: return whatever other days provided

      for (const ysp::EpgProgram& program : programs)
      {
        if (program.end <= start || program.start >= end)
          continue;

        const unsigned int uniqueId = MakeUniqueBroadcastId(channelUid, program.start);
        if (!seen.insert(uniqueId).second)
          continue;

        kodi::addon::PVREPGTag tag;
        tag.SetUniqueBroadcastId(uniqueId);
        tag.SetUniqueChannelId(uid);
        tag.SetTitle(program.title);
        tag.SetStartTime(program.start);
        tag.SetEndTime(program.end);

        results.Add(tag);
      }
    }

    return PVR_ERROR_NO_ERROR;
  }

  if (!CctvSubscribed())
    return PVR_ERROR_NO_ERROR;

  const cctv::ChannelInfo* info = cctv::FindChannelByUid(uid);
  if (info == nullptr)
    return PVR_ERROR_INVALID_PARAMETERS;

  if (addRemoteGuide("tv.cctv.com", info->name))
    return PVR_ERROR_NO_ERROR;

  m_epg.SetTodayTtlMinutes(EpgCacheMinutes());
  m_epg.SetHttpTimeoutSeconds(HttpTimeoutSeconds());

  std::unordered_set<unsigned int> seen;
  const std::vector<int> days = cctv::DaysForRange(start, end);

  for (const int day : days)
  {
    bool ok = true;
    const std::vector<cctv::EpgProgram> programs = m_epg.GetPrograms(info->key, day, ok);
    if (!ok)
      continue; // upstream failure: return whatever other days provided

    for (const cctv::EpgProgram& program : programs)
    {
      if (program.end <= start || program.start >= end)
        continue;

      const unsigned int uniqueId = MakeUniqueBroadcastId(channelUid, program.start);
      if (!seen.insert(uniqueId).second)
        continue;

      kodi::addon::PVREPGTag tag;
      tag.SetUniqueBroadcastId(uniqueId);
      tag.SetUniqueChannelId(uid);
      tag.SetTitle(program.title);
      tag.SetStartTime(program.start);
      tag.SetEndTime(program.end);
      if (!program.columnUrl.empty())
        tag.SetSeriesLink(program.columnUrl);

      results.Add(tag);
    }
  }

  // Always return success. Returning an error for a flaky public endpoint
  // makes Kodi show repeated error dialogs; an empty result is enough and the
  // failure was already logged.
  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR CInstanceWebTV::GetEPGTagStreamProperties(
    const kodi::addon::PVREPGTag& tag,
    std::vector<kodi::addon::PVRStreamProperty>& properties)
{
  const unsigned int uid = tag.GetUniqueChannelId();
  const time_t now = std::time(nullptr);
  const time_t start = tag.GetStartTime();
  const time_t end = tag.GetEndTime();

  if (start <= 0 || end <= start)
    return PVR_ERROR_NOT_IMPLEMENTED;

  if (uid >= prov::kHainanUidBase)
  {
    const prov::ChannelInfo* info = prov::FindByUid(uid);
    if (info == nullptr || !ProvSubscribed(info->site))
      return PVR_ERROR_NOT_IMPLEMENTED;

    m_provLive.SetHttpTimeoutSeconds(HttpTimeoutSeconds());

    std::string upstream;
    std::string error;
    const bool live = now < end;

    if (live)
    {
      if (now < start)
        return PVR_ERROR_NOT_IMPLEMENTED;

      if (!m_provLive.Resolve(*info, upstream, error))
      {
        kodi::Log(ADDON_LOG_ERROR, "pvr.webtv: cannot resolve %s for EPG: %s", info->name,
                  error.c_str());
        return PVR_ERROR_SERVER_ERROR;
      }
    }
    else
    {
      if (!prov::ChannelHasCatchup(*info))
        return PVR_ERROR_NOT_IMPLEMENTED;

      if (start < now - static_cast<time_t>(kCatchupDays) * 86400)
        return PVR_ERROR_NOT_IMPLEMENTED;

      if (!m_provLive.ResolveCatchup(*info, start, end, upstream, error))
      {
        kodi::Log(ADDON_LOG_ERROR, "pvr.webtv: cannot resolve %s catch-up: %s", info->name,
                  error.c_str());
        return PVR_ERROR_SERVER_ERROR;
      }

      kodi::Log(ADDON_LOG_INFO,
                "pvr.webtv: EPG catch-up for channel %u starting at %lld", uid,
                static_cast<long long>(start));
    }

    properties.emplace_back(PVR_STREAM_PROPERTY_STREAMURL,
                            prov::PlaybackUrl(upstream, info->site));
    properties.emplace_back(PVR_STREAM_PROPERTY_MIMETYPE, kHlsMimeType);
    if (live)
      properties.emplace_back(PVR_STREAM_PROPERTY_ISREALTIMESTREAM, "true");
    return PVR_ERROR_NO_ERROR;
  }

  if (uid >= kYangshipinUidBase)
  {
    if (!YangshipinSubscribed())
      return PVR_ERROR_NOT_IMPLEMENTED;

    const ysp::ChannelInfo* info = ysp::FindChannelByUid(uid - kYangshipinUidBase);
    if (info == nullptr)
      return PVR_ERROR_INVALID_PARAMETERS;

    // 央视频 only exposes the programme that is currently on air.
    if (now < start || now >= end)
      return PVR_ERROR_NOT_IMPLEMENTED;

    m_yspLive.SetHttpTimeoutSeconds(HttpTimeoutSeconds());

    std::string upstream;
    std::string error;
    if (!m_yspLive.Resolve(*info, upstream, error))
    {
      kodi::Log(ADDON_LOG_ERROR, "pvr.webtv: cannot resolve 央视频 channel %s for EPG: %s",
                info->name, error.c_str());
      return PVR_ERROR_SERVER_ERROR;
    }

    std::string streamUrl;
    if (!m_yspProxy.MakeUrl(upstream, streamUrl))
      streamUrl = upstream;

    properties.emplace_back(PVR_STREAM_PROPERTY_STREAMURL, streamUrl);
    properties.emplace_back(PVR_STREAM_PROPERTY_MIMETYPE, kHlsMimeType);
    return PVR_ERROR_NO_ERROR;
  }

  if (!CctvSubscribed())
    return PVR_ERROR_NOT_IMPLEMENTED;

  const cctv::ChannelInfo* info = cctv::FindChannelByUid(uid);
  if (info == nullptr)
    return PVR_ERROR_INVALID_PARAMETERS;

  std::string upstream;

  if (now < end)
  {
    // The programme is still on air (or has not started yet). Kodi normally
    // plays those through the channel stream, but it may also route them
    // through the EPG tag, so support that as well.
    if (now < start)
      return PVR_ERROR_NOT_IMPLEMENTED;
    upstream = info->liveUrl;
  }
  else
  {
    if (start < now - static_cast<time_t>(kCatchupDays) * 86400)
      return PVR_ERROR_NOT_IMPLEMENTED;

    // The catch-up endpoint returns the same classic-grid H5E segments as the
    // live stream, starting at the requested programme. Route it through the
    // decrypting proxy as well.
    upstream = cctv::BuildCatchupUrl(info->liveUrl, start);
  }

  std::string streamUrl;
  if (!m_proxy.MakeUrl(upstream, streamUrl))
    streamUrl = upstream;

  kodi::Log(ADDON_LOG_INFO, "pvr.webtv: EPG playback for channel %u starting at %lld (%s)", uid,
            static_cast<long long>(start), now < end ? "live" : "catch-up");

  properties.emplace_back(PVR_STREAM_PROPERTY_STREAMURL, streamUrl);
  properties.emplace_back(PVR_STREAM_PROPERTY_MIMETYPE, kHlsMimeType);

  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR CInstanceWebTV::IsEPGTagPlayable(const kodi::addon::PVREPGTag& tag,
                                           bool& isPlayable)
{
  // Kodi asks this while browsing the guide, so it must stay cheap: no proxy
  // start and no network access here. Without this override Kodi assumes that
  // no EPG tag can be played and archive playback is greyed out.
  isPlayable = false;

  const unsigned int uid = tag.GetUniqueChannelId();
  const time_t now = std::time(nullptr);
  const time_t start = tag.GetStartTime();
  const time_t end = tag.GetEndTime();

  if (start <= 0 || end <= start)
    return PVR_ERROR_NO_ERROR;

  if (uid >= prov::kHainanUidBase)
  {
    const prov::ChannelInfo* info = prov::FindByUid(uid);
    if (info == nullptr || !ProvSubscribed(info->site))
      return PVR_ERROR_NO_ERROR;

    if (now >= start && now < end)
    {
      isPlayable = true;
      return PVR_ERROR_NO_ERROR;
    }

    if (start > now || !prov::ChannelHasCatchup(*info))
      return PVR_ERROR_NO_ERROR;

    isPlayable = start >= now - static_cast<time_t>(kCatchupDays) * 86400;
    return PVR_ERROR_NO_ERROR;
  }

  if (uid >= kYangshipinUidBase)
  {
    if (!YangshipinSubscribed() || ysp::FindChannelByUid(uid - kYangshipinUidBase) == nullptr)
      return PVR_ERROR_NO_ERROR;

    // Only the current programme can be played from 央视频.
    isPlayable = now >= start && now < end;
    return PVR_ERROR_NO_ERROR;
  }

  if (!CctvSubscribed() || cctv::FindChannelByUid(uid) == nullptr)
    return PVR_ERROR_NO_ERROR;

  if (start > now)
    return PVR_ERROR_NO_ERROR;

  if (now < end)
  {
    // Currently on air: Kodi plays the live stream.
    isPlayable = true;
    return PVR_ERROR_NO_ERROR;
  }

  isPlayable = start >= now - static_cast<time_t>(kCatchupDays) * 86400;

  kodi::Log(ADDON_LOG_DEBUG,
            "pvr.webtv: IsEPGTagPlayable channel=%u start=%lld end=%lld now=%lld -> %d", uid,
            static_cast<long long>(start), static_cast<long long>(end),
            static_cast<long long>(now), isPlayable ? 1 : 0);
  return PVR_ERROR_NO_ERROR;
}

ADDON_STATUS CAddonWebTV::CreateInstance(const kodi::addon::IInstanceInfo& instance,
                                         KODI_ADDON_INSTANCE_HDL& hdl)
{
  if (instance.IsType(ADDON_INSTANCE_PVR))
  {
    hdl = new CInstanceWebTV(instance);
    return ADDON_STATUS_OK;
  }

  return ADDON_STATUS_UNKNOWN;
}

ADDONCREATOR(CAddonWebTV)
