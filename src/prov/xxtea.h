#pragma once

#include <string>

namespace prov
{

// 吉林网络广播电视台 (clientapi.jlntv.cn) and 内蒙古广播电视台
// (api-bt.nmtv.cn) wrap their JSON responses in the same XXTEA+Base64 scheme:
//
//   response body = "\"<base64>\""
//   plaintext     = XXTEA.decryptToString(base64, "5b28bae827e651b3")
//
// The implementation mirrors the site bundle's own XXTEA (little-endian
// uint32 words, 16-byte zero-padded key, `includeLength` trailer), so the
// decrypted bytes are byte-identical to what the web player sees.
bool XxteaDecryptToString(const std::string& base64, const std::string& key, std::string& out);

} // namespace prov
