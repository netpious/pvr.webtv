#pragma once

#include <string>
#include <vector>

namespace cctv
{

class HttpClient
{
public:
  // Performs a blocking GET. Returns false on transport/HTTP error and fills
  // `error` with a human-readable message. TLS verification is kept enabled.
  static bool Get(const std::string& url,
                  const std::vector<std::string>& headers,
                  int timeoutSeconds,
                  std::string& body,
                  std::string& error);

  // POST with a raw body (the caller sets Content-Type in `headers`).
  static bool Post(const std::string& url,
                   const std::vector<std::string>& headers,
                   const std::string& requestBody,
                   int timeoutSeconds,
                   std::string& body,
                   std::string& error);

  // 河南's edge rejects WinHTTP's TLS fingerprint, so the Windows add-on
  // retries that one source through Kodi's libcurl. Elsewhere this is the
  // normal transport (or the standalone curl client).
  static bool GetViaKodiVfs(const std::string& url,
                            const std::vector<std::string>& headers,
                            int timeoutSeconds,
                            std::string& body,
                            std::string& error);
};

} // namespace cctv
