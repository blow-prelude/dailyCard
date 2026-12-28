#include "web_client.hpp"
#include "native.hpp"

#include <winhttp.h>
#include <array>
#include <chrono>
#include <memory>

namespace dailycard::platform::win32 {
namespace {
using Handle = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;
using Clock = std::chrono::steady_clock;
constexpr std::size_t maxResponseSize = 8U * 1024 * 1024;

Unexpected networkFailure(DWORD code = GetLastError()) {
    const char* message = code == ERROR_WINHTTP_TIMEOUT ? "网页请求超时" :
                          code == ERROR_WINHTTP_SECURE_FAILURE ? "网页 TLS 验证失败" :
                          code == ERROR_WINHTTP_NAME_NOT_RESOLVED ? "网站域名解析失败" :
                          "网页连接失败";
    return fail(ErrorCode::NetworkUnreachable, "WinHTTP",
                std::string(message) + " (WinHTTP " + std::to_string(code) + ")", code);
}
} // namespace

Result<pal::HttpResponse> WebClient::execute(const pal::HttpRequest& request,
                                             const CancelToken& cancelToken) {
    if (cancelToken.isCancelled()) return fail(ErrorCode::Cancelled, "WinHTTP", "已取消网页请求");
    if (request.method != "GET" || !request.body.empty() || request.connectTimeoutMs <= 0 ||
        request.transferTimeoutMs <= 0 || (request.followRedirects && request.maxRedirects <= 0)) {
        return fail(ErrorCode::InvalidArgument, "WinHTTP", "需要有效的公开网页 GET 请求");
    }

    std::wstring headers;
    for (const auto& [name, value] : request.headers) {
        if ((name != "Accept" && name != "Accept-Language") ||
            value.find_first_of("\r\n") != std::string::npos) {
            return fail(ErrorCode::InvalidArgument, "WinHTTP", "不支持的公开网页请求头");
        }
        headers += wide(name + ": " + value + "\r\n");
    }

    const auto url = wide(request.url);
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwSchemeLength = parts.dwHostNameLength = parts.dwUrlPathLength = DWORD(-1);
    parts.dwUserNameLength = parts.dwPasswordLength = DWORD(-1);
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts) || !parts.dwHostNameLength ||
        parts.dwUserNameLength || parts.dwPasswordLength ||
        (parts.nScheme != INTERNET_SCHEME_HTTPS && parts.nScheme != INTERNET_SCHEME_HTTP)) {
        return fail(ErrorCode::InvalidArgument, "WinHTTP", "无效的公开网页地址");
    }

    const auto start = Clock::now();
    const auto deadline = start + std::chrono::milliseconds(request.transferTimeoutMs);
    Handle session(WinHttpOpen(L"Mozilla/5.0 DailyCard/1.0 (+https://dailycard.local)",
                               WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                               WINHTTP_NO_PROXY_BYPASS, 0), WinHttpCloseHandle);
    if (!session || !WinHttpSetTimeouts(session.get(), request.connectTimeoutMs,
                                        request.connectTimeoutMs, request.transferTimeoutMs,
                                        request.transferTimeoutMs)) return networkFailure();

    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    Handle connection(WinHttpConnect(session.get(), host.c_str(), parts.nPort, 0), WinHttpCloseHandle);
    if (!connection) return networkFailure();
    // With dwExtraInfoLength == 0 the path includes the query string.
    std::wstring path = parts.dwUrlPathLength ? std::wstring(parts.lpszUrlPath, parts.dwUrlPathLength) : L"/";
    if (const auto hash = path.find(L'#'); hash != std::wstring::npos) path.resize(hash);
    const DWORD flags = parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
    Handle req(WinHttpOpenRequest(connection.get(), L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                  WINHTTP_DEFAULT_ACCEPT_TYPES, flags), WinHttpCloseHandle);
    if (!req) return networkFailure();

    // Use the OS certificate policy and prevent silent use of Windows credentials or cookies.
    DWORD disabled = WINHTTP_DISABLE_AUTHENTICATION | WINHTTP_DISABLE_COOKIES;
    if (!request.followRedirects) disabled |= WINHTTP_DISABLE_REDIRECTS;
    DWORD redirects = request.maxRedirects;
    DWORD encoding = WINHTTP_DECOMPRESSION_FLAG_GZIP | WINHTTP_DECOMPRESSION_FLAG_DEFLATE;
    if (!WinHttpSetOption(req.get(), WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled)) ||
        !WinHttpSetOption(req.get(), WINHTTP_OPTION_DECOMPRESSION, &encoding, sizeof(encoding)) ||
        (request.followRedirects && !WinHttpSetOption(req.get(), WINHTTP_OPTION_MAX_HTTP_AUTOMATIC_REDIRECTS,
                                                      &redirects, sizeof(redirects)))) return networkFailure();

    if (!WinHttpSendRequest(req.get(), headers.c_str(), static_cast<DWORD>(headers.size()),
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(req.get(), nullptr)) return networkFailure();

    pal::HttpResponse response;
    DWORD status = 0;
    DWORD size = sizeof(status);
    if (!WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             nullptr, &status, &size, nullptr)) return networkFailure();
    response.statusCode = static_cast<int>(status);
    wchar_t contentType[512]{};
    size = sizeof(contentType);
    if (WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_CONTENT_TYPE, nullptr, contentType, &size, nullptr)) {
        response.headers["content-type"] = utf8(contentType);
    }
    size = 0;
    WinHttpQueryOption(req.get(), WINHTTP_OPTION_URL, nullptr, &size);
    std::wstring finalUrl(size / sizeof(wchar_t), L'\0');
    if (!size || !WinHttpQueryOption(req.get(), WINHTTP_OPTION_URL, finalUrl.data(), &size)) {
        return networkFailure();
    }
    response.finalUrl = utf8(finalUrl.c_str());

    std::array<char, 16384> buffer;
    for (;;) {
        if (cancelToken.isCancelled()) return fail(ErrorCode::Cancelled, "WinHTTP", "已取消网页请求");
        if (Clock::now() >= deadline) return networkFailure(ERROR_WINHTTP_TIMEOUT);
        DWORD read = 0;
        if (!WinHttpReadData(req.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &read)) {
            return networkFailure();
        }
        if (!read) break;
        if (response.body.size() + read > maxResponseSize) {
            return fail(ErrorCode::ExtractionFailed, "WinHTTP", "网页超过 8 MiB 限制");
        }
        response.body.append(buffer.data(), read);
    }
    response.elapsedMs = static_cast<int>(
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count());
    return response;
}

} // namespace dailycard::platform::win32
