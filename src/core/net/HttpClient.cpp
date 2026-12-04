#include "HttpClient.h"

#include <curl/curl.h>

#include <mutex>

namespace tcmt {
namespace net {
namespace {

std::once_flag g_curlInit;
bool g_curlReady = false;

constexpr size_t kMaxResponseBytes = 8u * 1024u * 1024u;

size_t WriteBody(char* data, size_t size, size_t count, void* user) {
    auto* out = static_cast<std::string*>(user);
    const size_t bytes = size * count;
    if (out->size() + bytes > kMaxResponseBytes) return 0;  // abort the transfer
    out->append(data, bytes);
    return bytes;
}

}  // namespace

bool GlobalInit() {
    std::call_once(g_curlInit, [] {
        g_curlReady = curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK;
    });
    return g_curlReady;
}

bool IsSafeToken(const std::string& token) {
    if (token.empty() || token.size() > 512) return false;
    for (const unsigned char c : token) {
        const bool alnum = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z')
                           || (c >= 'a' && c <= 'z');
        const bool punct = c == '-' || c == '.' || c == '_' || c == '~'
                           || c == '+' || c == '/' || c == '=';
        if (!alnum && !punct) return false;
    }
    return true;
}

HttpResponse Post(const std::string& url, const std::string& body,
                  const HttpOptions& options) {
    HttpResponse result;
    if (!GlobalInit()) {
        result.error = "curl_global_init failed";
        return result;
    }

    CURL* handle = curl_easy_init();
    if (!handle) {
        result.error = "curl_easy_init failed";
        return result;
    }

    curl_slist* headers = nullptr;
    headers = curl_slist_append(headers, "Content-Type: application/json");
    // Suppresses the 100-continue round trip some servers stall on.
    headers = curl_slist_append(headers, "Expect:");

    curl_easy_setopt(handle, CURLOPT_URL, url.c_str());
    curl_easy_setopt(handle, CURLOPT_POST, 1L);
    curl_easy_setopt(handle, CURLOPT_POSTFIELDS, body.c_str());
    curl_easy_setopt(handle, CURLOPT_POSTFIELDSIZE_LARGE,
                     static_cast<curl_off_t>(body.size()));
    curl_easy_setopt(handle, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(handle, CURLOPT_TIMEOUT, options.timeoutSec);
    curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT, options.connectTimeoutSec);
    curl_easy_setopt(handle, CURLOPT_FOLLOWLOCATION,
                     options.followRedirects ? 1L : 0L);
    curl_easy_setopt(handle, CURLOPT_MAXREDIRS, 3L);
    curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, WriteBody);
    curl_easy_setopt(handle, CURLOPT_WRITEDATA, &result.body);
    // Empty means "whatever this archive can decode"; it currently includes
    // zstd from the bundled submodule. A build without codecs sends nothing.
    curl_easy_setopt(handle, CURLOPT_ACCEPT_ENCODING, "");
    if (options.insecure) {
        curl_easy_setopt(handle, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(handle, CURLOPT_SSL_VERIFYHOST, 0L);
    }

    const CURLcode rc = curl_easy_perform(handle);
    if (rc != CURLE_OK) {
        result.error = curl_easy_strerror(rc);
        result.body.clear();
    } else {
        curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &result.status);
    }

    curl_slist_free_all(headers);
    curl_easy_cleanup(handle);
    return result;
}

}  // namespace net
}  // namespace tcmt
