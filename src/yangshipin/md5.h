#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace ysp
{

// Lowercase hex MD5 of the given bytes, as used by every Yangshipin signature.
std::string Md5Hex(const std::string& data);

// Raw 16-byte MD5 digest.
void Md5(const std::uint8_t* data, std::size_t size, std::uint8_t out[16]);

} // namespace ysp
