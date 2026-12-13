#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace ysp
{

// Public identifiers of the Yangshipin PC web player. They are not secrets in
// any meaningful sense: they are sent by every browser that opens
// https://yangshipin.cn/tv.
inline constexpr const char* kYspAppId = "519748109";
inline constexpr const char* kPlatform = "5910204";
inline constexpr const char* kAppVersion = "V1.0.0";
inline constexpr const char* kChannel = "ysp_tx";
inline constexpr const char* kOpenapiAppId = "59306155";
inline constexpr const char* kOpenapiSecret =
    "b42702bf7309a179d102f3d51b1add2fda0bc7ada64cb801";
inline constexpr const char* kUserAgent =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
    "(KHTML, like Gecko) Chrome/141.0.0.0 Safari/537.36";

// Random helpers -----------------------------------------------------------

// `ABCDEFGHIJKlMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789`, i.e. the
// exact alphabet the site uses for its random tokens (including the missing
// 'l'/'m' typo, kept so token lengths stay comparable).
std::string RandomToken(std::size_t length);

std::string RandomHex(std::size_t byteCount);

// The site stores a 20-character device id in the `guid` cookie:
// "mw" + 8 random characters + "_" + 9 random characters. It must be exactly
// 20 characters because `yspticket` packs it into a fixed 20-byte field.
std::string NewGuid();

// Signatures ---------------------------------------------------------------

// Joins "key=value" pairs with '&' in the order given and appends `secret`.
// The caller is responsible for providing the keys in the order the site's
// compressor uses (plain sort or locale-aware sort).
std::string JoinKv(const std::vector<std::pair<std::string, std::string>>& fields,
                   const std::string& secret);

// Java's String.hashCode() over UTF-16 code units.
std::int32_t JavaHash(const std::string& value);

// Playback key sent as `cKey`: "--01" + uppercase hex of
// AES-128-CBC-PKCS7("|" + hash + "|cnlid|ts|...").
std::string MakeCKey(const std::string& cnlid, const std::string& guid, long long unixSeconds);

// Ceiling of 62 XOR-keyed bytes sent as `yspticket`.
std::string MakeYspTicket(const std::string& livePid,
                         const std::string& unixSeconds,
                         const std::string& guid,
                         const std::string& appId);

// md5(guid;host;token;protocol;yspappid;input;)
std::string MakeOpenapiSignature(const std::string& guid,
                                const std::string& host,
                                const std::string& protocol,
                                const std::string& token,
                                const std::string& input);

// Shared secrets for the two signed request families.
std::string AuthSecret();
std::string LiveSecret();

} // namespace ysp
