#pragma once

#include <cstddef>
#include <string>

namespace prov
{

// The remaining provincial sources sign their requests with primitives that
// Kodi does not expose: 河南 and 新疆 use SHA-256 proof-of-work, 江苏 and 山东
// sign with MD5 (already available), and 上海/新疆 exchange RSA PKCS#1 v1.5
// blocks. Everything here is self-contained so the add-on keeps no external
// crypto dependency.

std::string Base64Encode(const std::string& value);
bool Base64Decode(const std::string& value, std::string& out);

// Lowercase hex SHA-256 of the given bytes.
std::string Sha256Hex(const std::string& value);

// `length` random lowercase hex characters (e.g. a 32-character UUID).
std::string RandomHex(std::size_t length);

// `length` random alphanumerics, used for the API nonce.
std::string RandomAlnum(std::size_t length);

// PEM SubjectPublicKeyInfo (the "BEGIN PUBLIC KEY" form). `data` is encrypted
// with PKCS#1 v1.5 type 2 padding; the result is the raw ciphertext block.
bool RsaPublicEncryptPkcs1(const std::string& pem, const std::string& data, std::string& out);

// Decrypts a concatenation of fixed-size blocks that the server produced with
// its private key (PKCS#1 v1.5 type 1 padding). Used by 上海, whose live URL is
// split into 128-byte blocks.
bool RsaPublicDecryptPkcs1(const std::string& pem, const std::string& cipher, std::string& out);

} // namespace prov
