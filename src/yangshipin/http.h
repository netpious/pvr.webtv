#pragma once

#include <string>
#include <vector>

namespace ysp
{

// Blocking HTTP client. GET is used for the channel list and the EPG, POST for
// the signed player endpoints. TLS verification stays enabled everywhere.
class HttpClient
{
public:
  // Returns false on transport/HTTP error and fills `error` with a readable
  // message (including the HTTP status for non-2xx responses).
  static bool Get(const std::string& url,
                  const std::vector<std::string>& headers,
                  int timeoutSeconds,
                  std::string& body,
                  std::string& error);

  static bool Post(const std::string& url,
                   const std::vector<std::string>& headers,
                   const std::string& requestBody,
                   int timeoutSeconds,
                   std::string& body,
                   std::string& error);
};

} // namespace ysp
