#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace ysp
{

// AES-128-CBC with PKCS#7 padding. Yangshipin's `cKey` parameter is the
// uppercase hex of the encrypt construction; 山东 uses the same cipher to
// decrypt its exchange response, so the inverse cipher is included as well.
std::string Aes128CbcEncrypt(const std::uint8_t* key,
                             std::size_t keySize,
                             const std::uint8_t* iv,
                             std::size_t ivSize,
                             const std::string& plaintext);

bool Aes128CbcDecrypt(const std::uint8_t* key,
                      std::size_t keySize,
                      const std::uint8_t* iv,
                      std::size_t ivSize,
                      const std::string& cipher,
                      std::string& plaintext);

} // namespace ysp
