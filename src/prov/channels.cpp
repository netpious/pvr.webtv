#include "channels.h"

namespace prov
{

// The tables are deliberately static: every URL is resolved at playback time
// from the channel key, so only names and keys are fixed here. Hainan's EPG
// endpoint and Shanxi's EPG files use their own numeric ids, kept in `epg`.
const ChannelInfo kChannels[] = {
    // 海南网络广播电视台: plain JSON channel list + 7-day EPG.
    {1, Site::Hainan, "海南卫视", "STHaiNan_channel_lywsgq", "13", "", ""},
    {2, Site::Hainan, "三沙卫视", "STHaiNan_channel_ssws", "5", "", ""},
    {3, Site::Hainan, "海南自贸", "jjpd", "1", "", ""},
    {4, Site::Hainan, "海南新闻", "STHaiNan_channel_xwpd", "3", "", ""},
    {5, Site::Hainan, "海南社会与法", "ggpd", "4", "", ""},
    {6, Site::Hainan, "海南文旅", "wlpd", "6", "", ""},
    {7, Site::Hainan, "海南少儿", "sepd", "7", "", ""},

    // 福建网络广播电视台: channel_info.php returns a ready-to-use m3u8.
    {1, Site::Fujian, "综合频道", "4", "", "", ""},
    {2, Site::Fujian, "东南卫视", "5", "", "", ""},
    {3, Site::Fujian, "海峡卫视", "3", "", "", ""},
    {4, Site::Fujian, "新闻频道", "13", "", "", ""},
    {5, Site::Fujian, "文旅·体育频道", "8", "", "", ""},
    {6, Site::Fujian, "少儿频道", "2", "", "", ""},

    // 视界网 (重庆网络广播电视台): the public TV list currently exposes one
    // live CQTV channel; getLiveUrl wraps it in a short-lived CDN URL.
    {1, Site::Chongqing, "CQTV新闻", "3", "", "", ""},

    // 贵州网络广播电视台: one JSON document per channel, signed stream URL.
    {1, Site::Guizhou, "贵州卫视", "ch01", "", "", ""},
    {2, Site::Guizhou, "公共频道", "ch02", "", "", ""},
    {3, Site::Guizhou, "影视文艺频道", "ch03", "", "", ""},
    {4, Site::Guizhou, "大众生活频道", "ch04", "", "", ""},
    {5, Site::Guizhou, "生态·乡村频道", "ch05", "", "", ""},
    {6, Site::Guizhou, "科教健康频道", "ch06", "", "", ""},
    {7, Site::Guizhou, "贵州经济频道", "ch09", "", "", ""},
    {8, Site::Guizhou, "家有购物", "ch10", "", "", ""},

    // 山西网络广播电视台: the player derives a per-day URL token from the
    // channel id, see live.cpp. SXTV1..SXTV5 are the matching EPG files.
    {1, Site::Shanxi, "山西卫视", "q8RVWgs", "1", "1000", ""},
    {2, Site::Shanxi, "黄河电视台", "lce1mC4", "2", "800", ""},
    {3, Site::Shanxi, "山西经济与科技", "4j01KWX", "3", "800", ""},
    {4, Site::Shanxi, "山西影视", "Md571Kv", "4", "800", ""},
    {5, Site::Shanxi, "山西社会与法", "p4y5do9", "5", "500", ""},
    {6, Site::Shanxi, "山西文体生活", "Y00Xezi", "", "800", ""},

    // 内蒙古广播电视台 (奔腾融媒): the stream id is the `id` field of the
    // XXTEA-encrypted /broadcast/list response; the resolver refetches it
    // because the CDN token inside data.streamUrl is short-lived.
    {1, Site::Neimenggu, "内蒙古卫视", "3845522", "", "", ""},
    {2, Site::Neimenggu, "内蒙古蒙古语卫视", "2315", "", "", ""},
    {3, Site::Neimenggu, "新闻综合", "2316", "", "", ""},
    {4, Site::Neimenggu, "经济生活", "2317", "", "", ""},
    {5, Site::Neimenggu, "少儿频道", "2318", "", "", ""},
    {6, Site::Neimenggu, "文体娱乐", "2319", "", "", ""},
    {7, Site::Neimenggu, "农牧频道", "2320", "", "", ""},
    {8, Site::Neimenggu, "内蒙古蒙古语文化频道", "2321", "", "", ""},
    {9, Site::Neimenggu, "呼和浩特", "2331", "", "", ""},
    {10, Site::Neimenggu, "包头", "2358", "", "", ""},
    {11, Site::Neimenggu, "乌海", "2355", "", "", ""},
    {12, Site::Neimenggu, "赤峰", "2351", "", "", ""},
    {13, Site::Neimenggu, "呼伦贝尔", "2356", "", "", ""},
    {14, Site::Neimenggu, "兴安盟", "2357", "", "", ""},
    {15, Site::Neimenggu, "通辽", "2353", "", "", ""},
    {16, Site::Neimenggu, "锡林郭勒", "2346", "", "", ""},
    {17, Site::Neimenggu, "乌兰察布", "2354", "", "", ""},
    {18, Site::Neimenggu, "鄂尔多斯", "2349", "", "", ""},
    {19, Site::Neimenggu, "巴彦淖尔", "2348", "", "", ""},
    {20, Site::Neimenggu, "阿拉善", "2347", "", "", ""},

    // 吉林网络广播电视台: same XXTEA envelope as 内蒙古. The `id` is the
    // broadcast item id in /broadcast/list.
    {1, Site::Jilin, "吉林卫视", "1531", "", "", ""},
    {2, Site::Jilin, "都市频道", "1532", "", "", ""},
    {3, Site::Jilin, "生活频道", "1534", "", "", ""},
    {4, Site::Jilin, "影视频道", "1535", "", "", ""},
    {5, Site::Jilin, "乡村频道", "1536", "", "", ""},
    {6, Site::Jilin, "综艺·文化频道", "1538", "", "", ""},
    {7, Site::Jilin, "长春综合", "812402", "", "", ""},
    {8, Site::Jilin, "吉林新闻综合", "812373", "", "", ""},
    {9, Site::Jilin, "四平新闻综合", "812374", "", "", ""},
    {10, Site::Jilin, "辽源新闻综合", "812376", "", "", ""},
    {11, Site::Jilin, "通化新闻综合", "812379", "", "", ""},
    {12, Site::Jilin, "白山新闻综合", "812383", "", "", ""},
    {13, Site::Jilin, "白城新闻综合", "812380", "", "", ""},
    {14, Site::Jilin, "松原新闻综合", "812382", "", "", ""},
    {15, Site::Jilin, "延边卫视", "812244", "", "", ""},

    // 江西网络广播电视台: the key is the stream name used by both the
    // liveauth token request and the yun-live CDN path.
    {1, Site::Jiangxi, "江西卫视", "tv_jxtv1.m3u8", "", "", ""},
    {2, Site::Jiangxi, "都市频道", "tv_jxtv2.m3u8", "", "", ""},
    {3, Site::Jiangxi, "经济生活频道", "tv_jxtv3_hd.m3u8", "", "", ""},
    {4, Site::Jiangxi, "公共·农业频道", "tv_jxtv5.m3u8", "", "", ""},
    {5, Site::Jiangxi, "少儿频道", "tv_jxtv6.m3u8", "", "", ""},
    {6, Site::Jiangxi, "新闻频道", "tv_jxtv7.m3u8", "", "", ""},
    {7, Site::Jiangxi, "移动电视频道", "tv_jxtv8.m3u8", "", "", ""},
    {8, Site::Jiangxi, "陶瓷频道", "tv_taoci.m3u8", "", "", ""},

    // 云南广播电视台: the key is the `name` parameter of getRq; the resolver
    // picks the current `jmd` entry and requests its DVR window. `epg` is only
    // a non-empty marker because the guide comes from the same response.
    {1, Site::Yunnan, "云南卫视", "yunnanweishi", "1", "", ""},
    {2, Site::Yunnan, "云南都市", "yunnandushi", "1", "", ""},
    {3, Site::Yunnan, "云南公共", "yunnangonggong", "1", "", ""},
    {4, Site::Yunnan, "云南国际", "yunnanguoji", "1", "", ""},

    // 深圳广播电影电视集团: info.json lists 12 channels; only the eight TV
    // ones (500 kbps) are exposed here. The key API returns an obfuscated
    // stream id, see live.cpp. `rate` is the CDN path segment (500, not 64).
    {1, Site::Shenzhen, "深圳卫视", "AxeFRth", "", "500", ""},
    {2, Site::Shenzhen, "深圳都市频道", "ZwxzUXr", "", "500", ""},
    {3, Site::Shenzhen, "深圳电视剧频道", "4azbkoY", "", "500", ""},
    {4, Site::Shenzhen, "深圳少儿频道", "1SIQj6s", "", "500", ""},
    {5, Site::Shenzhen, "宜和购物频道", "BJ5u5k2", "", "500", ""},
    {6, Site::Shenzhen, "深圳卫视-4K", "R77mK1v", "", "500", ""},
    {7, Site::Shenzhen, "国际频道", "sztvgjpd", "", "500", ""},
    {8, Site::Shenzhen, "移动频道", "wDF6KJ3", "", "500", ""},

    // 河南广播电视台: the list endpoint is signed with SHA-256, and the key is
    // the `cid`. 梨园/文物宝库/武术世界 are served from the dxtx CDN.
    {1, Site::Henan, "河南卫视", "145", "", "", ""},
    {2, Site::Henan, "河南新闻", "149", "", "", ""},
    {3, Site::Henan, "河南都市", "141", "", "", ""},
    {4, Site::Henan, "河南民生", "146", "", "", ""},
    {5, Site::Henan, "河南法治", "147", "", "", ""},
    {6, Site::Henan, "河南公共", "151", "", "", ""},
    {7, Site::Henan, "河南乡村", "152", "", "", ""},
    {8, Site::Henan, "河南电视剧", "148", "", "", ""},
    {9, Site::Henan, "梨园频道", "154", "", "", ""},
    {10, Site::Henan, "文物宝库", "155", "", "", ""},
    {11, Site::Henan, "武术世界", "156", "", "", ""},
    {12, Site::Henan, "国学频道", "194", "", "", ""},
    {13, Site::Henan, "欢腾购物", "150", "", "", ""},

    // 上海广播电视台 (看看新闻): the key is the channel id used by both the
    // programme detail (live address) and guide endpoints. 新闻综合's detail
    // occasionally returns an empty live address; the rest are always live.
    {1, Site::Shanghai, "东方卫视", "1", "1", "", ""},
    {2, Site::Shanghai, "新闻综合", "2", "2", "", ""},
    {3, Site::Shanghai, "第一财经", "5", "5", "", ""},
    {4, Site::Shanghai, "五星体育", "10", "10", "", ""},
    {5, Site::Shanghai, "都市频道", "4", "4", "", ""},
    {6, Site::Shanghai, "哈哈炫动", "9", "9", "", ""},

    // 江苏广播电视台 (荔枝新闻): the key is the nav `extraId`; the EPG endpoint
    // takes the same id.
    {1, Site::Jiangsu, "江苏卫视", "670", "670", "", ""},
    {2, Site::Jiangsu, "江苏卫视4K超高清", "676", "676", "", ""},
    {3, Site::Jiangsu, "江苏城市", "669", "669", "", ""},
    {4, Site::Jiangsu, "江苏综艺", "663", "663", "", ""},
    {5, Site::Jiangsu, "江苏影视", "664", "664", "", ""},
    {6, Site::Jiangsu, "江苏新闻", "668", "668", "", ""},
    {7, Site::Jiangsu, "江苏教育", "666", "666", "", ""},
    {8, Site::Jiangsu, "体育休闲", "665", "665", "", ""},
    {9, Site::Jiangsu, "优漫卡通", "667", "667", "", ""},
    {10, Site::Jiangsu, "江苏国际", "671", "671", "", ""},

    // 山东广播电视台 (闪电新闻): the key is the channel `cid` used by the
    // signed exchange endpoint. Only 山东卫视's EPG channel id is known.
    {1, Site::Shandong, "山东卫视", "24581", "24", "", ""},
    {2, Site::Shandong, "新闻频道", "24602", "", "", ""},
    {3, Site::Shandong, "齐鲁频道", "24584", "", "", ""},
    {4, Site::Shandong, "体育休闲频道", "24587", "", "", ""},
    {5, Site::Shandong, "生活频道", "24596", "", "", ""},
    {6, Site::Shandong, "综艺频道", "24593", "", "", ""},
    {7, Site::Shandong, "农科频道", "24599", "", "", ""},
    {8, Site::Shandong, "文旅频道", "24590", "", "", ""},
    {9, Site::Shandong, "少儿频道", "24605", "", "", ""},

    // 新疆广播电视台: the signed channel list returns the CDN URL, keyed by
    // the numeric channel `Id`. The two `IsForbidden` entertainment channels
    // are omitted; the guide endpoint uses the same id.
    {1, Site::Xinjiang, "新疆卫视", "1", "1", "", ""},
    {2, Site::Xinjiang, "维吾尔语新闻综合", "3", "3", "", ""},
    {3, Site::Xinjiang, "哈萨克语新闻综合", "4", "4", "", ""},
    {4, Site::Xinjiang, "汉语体育健康", "21", "21", "", ""},
    // 少儿 has a live stream but its guide endpoint returns no programmes, so
    // leave the EPG id empty instead of requesting an always-empty guide.
    {5, Site::Xinjiang, "少儿频道", "23", "", "", ""},
};

const std::size_t kChannelCount = sizeof(kChannels) / sizeof(kChannels[0]);

unsigned int SiteBase(Site site)
{
  switch (site)
  {
    case Site::Hainan:
      return kHainanUidBase;
    case Site::Fujian:
      return kFujianUidBase;
    case Site::Chongqing:
      return kChongqingUidBase;
    case Site::Guizhou:
      return kGuizhouUidBase;
    case Site::Shanxi:
      return kShanxiUidBase;
    case Site::Neimenggu:
      return kNeimengguUidBase;
    case Site::Jilin:
      return kJilinUidBase;
    case Site::Jiangxi:
      return kJiangxiUidBase;
    case Site::Yunnan:
      return kYunnanUidBase;
    case Site::Shenzhen:
      return kShenzhenUidBase;
    case Site::Henan:
      return kHenanUidBase;
    case Site::Shanghai:
      return kShanghaiUidBase;
    case Site::Jiangsu:
      return kJiangsuUidBase;
    case Site::Shandong:
      return kShandongUidBase;
    case Site::Xinjiang:
      return kXinjiangUidBase;
  }
  return 0;
}

unsigned int GlobalUid(const ChannelInfo& channel)
{
  return SiteBase(channel.site) + channel.uid;
}

const ChannelInfo* FindByUid(unsigned int uid)
{
  for (std::size_t i = 0; i < kChannelCount; ++i)
  {
    if (GlobalUid(kChannels[i]) == uid)
      return &kChannels[i];
  }
  return nullptr;
}

} // namespace prov
