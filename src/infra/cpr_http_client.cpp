#include "infra/cpr_http_client.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cpr/cpr.h>
#include <cstdint>

namespace dailycard::infra {

namespace {

bool startsWithIgnoreCase(std::string_view text, std::string_view prefix) noexcept {
    if (text.size() < prefix.size()) {
        return false;
    }
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(text[i])) !=
            std::tolower(static_cast<unsigned char>(prefix[i]))) {
            return false;
        }
    }
    return true;
}

std::string toLowerAscii(std::string_view sv) {
    std::string out(sv.size(), '\0');
    for (std::size_t i = 0; i < sv.size(); ++i) {
        out[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(sv[i])));
    }
    return out;
}

} // namespace

Result<pal::HttpResponse> CprHttpClient::execute(const pal::HttpRequest& request,
                                                 const CancelToken& cancelToken) {
    if (cancelToken.isCancelled()) {
        return fail(ErrorCode::Cancelled, "CprHttpClient", "Request cancelled before start");
    }

    const bool isHttp = startsWithIgnoreCase(request.url, "http://");
    const bool isHttps = startsWithIgnoreCase(request.url, "https://");
    if (!isHttp && !isHttps) {
        return fail(ErrorCode::InvalidArgument,
                    "CprHttpClient",
                    "URL must start with http:// or https://");
    }
    const std::size_t schemeLen = isHttps ? 8U : 7U;
    if (request.url.size() <= schemeLen || request.url[schemeLen] == '/') {
        return fail(ErrorCode::InvalidArgument, "CprHttpClient", "URL host must not be empty");
    }

    if (request.method != "GET" && request.method != "POST") {
        return fail(ErrorCode::InvalidArgument,
                    "CprHttpClient",
                    "Unsupported HTTP method: " + request.method);
    }
    if (request.connectTimeoutMs <= 0 || request.transferTimeoutMs <= 0) {
        return fail(ErrorCode::InvalidArgument,
                    "CprHttpClient",
                    "HTTP timeouts must be strictly positive");
    }
    if (request.followRedirects && request.maxRedirects <= 0) {
        return fail(ErrorCode::InvalidArgument,
                    "CprHttpClient",
                    "maxRedirects must be positive when followRedirects is enabled");
    }

    try {
        cpr::Session session;
        session.SetUrl(cpr::Url{request.url});
        session.SetConnectTimeout(cpr::ConnectTimeout{request.connectTimeoutMs});
        session.SetTimeout(cpr::Timeout{request.transferTimeoutMs});

        if (request.followRedirects) {
            session.SetRedirect(
                cpr::Redirect{static_cast<long>(request.maxRedirects),
                              true,
                              false,
                              cpr::PostRedirectFlags::POST_ALL});
        } else {
            session.SetRedirect(cpr::Redirect{0L, false, false, cpr::PostRedirectFlags::NONE});
        }

        cpr::Header headers;
        headers.emplace("User-Agent",
                        "Mozilla/5.0 DailyCard/1.0 (+https://dailycard.local)");
        // CPR lets libcurl advertise only the encodings supported by this build.
        for (const auto& [k, v] : request.headers) {
            headers[k] = v;
        }
        session.SetHeader(headers);

        if (request.method == "POST") {
            session.SetBody(cpr::Body{request.body});
        }

        session.SetProgressCallback(cpr::ProgressCallback{
            [&cancelToken](cpr::cpr_pf_arg_t,
                           cpr::cpr_pf_arg_t,
                           cpr::cpr_pf_arg_t,
                           cpr::cpr_pf_arg_t,
                           std::intptr_t) -> bool { return !cancelToken.isCancelled(); }});

        const auto started = std::chrono::steady_clock::now();
        cpr::Response raw = (request.method == "POST") ? session.Post() : session.Get();
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::steady_clock::now() - started)
                                 .count();

        if (cancelToken.isCancelled() ||
            raw.error.code == cpr::ErrorCode::REQUEST_CANCELLED) {
            return fail(ErrorCode::Cancelled, "CprHttpClient", "HTTP request cancelled");
        }

        if (raw.error.code != cpr::ErrorCode::OK) {
            // A response timeout can mean the server already accepted a paid request.
            // Only classify failures before any HTTP bytes were sent as safe to retry.
            const auto code = raw.error.code;
            long sent = -1;
            const bool transient = code == cpr::ErrorCode::OPERATION_TIMEDOUT ||
                                   code == cpr::ErrorCode::CONNECTION_FAILURE ||
                                   code == cpr::ErrorCode::HOST_RESOLUTION_FAILURE;
            if (transient && curl_easy_getinfo(session.GetCurlHolder()->handle,
                                               CURLINFO_REQUEST_SIZE, &sent) == CURLE_OK &&
                sent == 0) {
                return fail(ErrorCode::ConnectionNotEstablished, "CprHttpClient",
                            "连接未建立，请求尚未发出（耗时 " + std::to_string(elapsed) + " ms）",
                            static_cast<int>(code));
            }
            // Schannel can append system-codepage bytes that are invalid in a JSON IPC message.
            if (code == cpr::ErrorCode::SSL_CONNECT_ERROR) {
                const bool offline = raw.error.message.find("CRYPT_E_REVOCATION_OFFLINE") !=
                                     std::string::npos;
                return fail(ErrorCode::NetworkUnreachable, "CprHttpClient",
                            offline ? "证书吊销服务不可达（CRYPT_E_REVOCATION_OFFLINE）"
                                    : "TLS 握手失败，请检查网络或代理连接",
                            static_cast<int>(code));
            }
            return fail(ErrorCode::NetworkUnreachable,
                        "CprHttpClient",
                        raw.error.message.empty() ? "Network request failed" : raw.error.message,
                        static_cast<int>(raw.error.code));
        }

        pal::HttpResponse out;
        out.statusCode = static_cast<int>(raw.status_code);
        out.body = std::move(raw.text);
        out.finalUrl = raw.url.str();
        out.elapsedMs = static_cast<int>(elapsed);
        for (const auto& [hk, hv] : raw.header) {
            out.headers[toLowerAscii(hk)] = hv;
        }
        return out;
    } catch (const std::exception& ex) {
        return fail(ErrorCode::NetworkUnreachable, "CprHttpClient", ex.what());
    }
}

} // namespace dailycard::infra
