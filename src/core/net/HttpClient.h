#pragma once

#include <string>

namespace tcmt {
namespace net {

// Minimal POST-only wrapper around libcurl. The probe thread is the only
// caller, so a handle per request is cheaper to reason about than a pooled
// one; the static library keeps the process free of a runtime curl
// dependency.
struct HttpResponse {
    long status = 0;      // 0 means the request never produced an HTTP status
    std::string body;
    std::string error;    // curl error string when status == 0
};

struct HttpOptions {
    long timeoutSec = 10;
    long connectTimeoutSec = 5;
    bool insecure = false;
    bool followRedirects = false;
};

// Idempotent; safe to call from any thread.
bool GlobalInit();

// Bearer tokens are pasted into an HTTP header verbatim. Reject anything that
// could terminate the header line or smuggle a second one: only the unreserved
// URL characters plus the three base64 variants are accepted.
bool IsSafeToken(const std::string& token);

HttpResponse Post(const std::string& url, const std::string& body,
                  const HttpOptions& options = {});

}  // namespace net
}  // namespace tcmt
