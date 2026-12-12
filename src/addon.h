#pragma once

#include <string>
#include <vector>

#include <kodi/AddonBase.h>
#include <kodi/addon-instance/PVR.h>

#include "epg.h"
#include "prov/channels.h"
#include "prov/epg.h"
#include "prov/live.h"
#include "proxy.h"
#include "xmltv/xmltv.h"
#include "yangshipin/epg.h"
#include "yangshipin/live.h"
#include "yangshipin/proxy.h"

class ATTR_DLL_LOCAL CInstanceWebTV : public kodi::addon::CInstancePVRClient
{
public:
  explicit CInstanceWebTV(const kodi::addon::IInstanceInfo& instance);
  ~CInstanceWebTV() override = default;

  PVR_ERROR GetCapabilities(kodi::addon::PVRCapabilities& capabilities) override;

  PVR_ERROR GetBackendName(std::string& name) override;
  PVR_ERROR GetBackendVersion(std::string& version) override;
  PVR_ERROR GetBackendHostname(std::string& hostname) override;
  PVR_ERROR GetConnectionString(std::string& connection) override;

  PVR_ERROR GetChannelsAmount(int& amount) override;
  PVR_ERROR GetChannels(bool radio, kodi::addon::PVRChannelsResultSet& results) override;

  PVR_ERROR GetChannelStreamProperties(
      const kodi::addon::PVRChannel& channel,
      std::vector<kodi::addon::PVRStreamProperty>& properties) override;

  PVR_ERROR GetEPGForChannel(int channelUid,
                             time_t start,
                             time_t end,
                             kodi::addon::PVREPGTagsResultSet& results) override;

  PVR_ERROR GetEPGTagStreamProperties(
      const kodi::addon::PVREPGTag& tag,
      std::vector<kodi::addon::PVRStreamProperty>& properties) override;

  PVR_ERROR IsEPGTagPlayable(const kodi::addon::PVREPGTag& tag,
                             bool& isPlayable) override;

private:
  // The subscription toggles in resources/settings.xml.
  bool CctvSubscribed();
  bool YangshipinSubscribed();
  bool ProvSubscribed(prov::Site site);

  int EpgCacheMinutes();
  int HttpTimeoutSeconds();

  // Settings from resources/settings.xml. `host` is the source key shared with
  // the subscription toggles (for example "www.hnntv.cn").
  bool BuiltinLogoEnabled();
  std::string RemoteEpgUrl(const std::string& host);

  cctv::EpgRepository m_epg;
  cctv::HlsProxy m_proxy;

  // 央视频 channels are resolved through a signed player API chain and their
  // segments are CMG-encrypted, so they need their own resolver and proxy.
  ysp::EpgRepository m_yspEpg;
  ysp::LiveResolver m_yspLive;
  ysp::HlsProxy m_yspProxy;

  // The nine provincial sources publish plain TS HLS streams: one JSON lookup
  // (or a computed day token for Shanxi) and no local proxy. The sites that
  // check the Referer get it through Kodi's "|Referer=..." URL option.
  prov::EpgRepository m_provEpg;
  prov::LiveResolver m_provLive;

  // Optional user-supplied XMLTV guide, selected per source.
  xmltv::Repository m_xmltv;
};

class ATTR_DLL_LOCAL CAddonWebTV : public kodi::addon::CAddonBase
{
public:
  CAddonWebTV() = default;

  ADDON_STATUS CreateInstance(const kodi::addon::IInstanceInfo& instance,
                              KODI_ADDON_INSTANCE_HDL& hdl) override;
};
