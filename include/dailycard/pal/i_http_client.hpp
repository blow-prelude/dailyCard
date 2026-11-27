#pragma once

#include "dailycard/common/cancel_token.hpp"
#include "dailycard/common/result.hpp"
#include <map>
#include <string>

namespace dailycard::pal {

struct HttpRequest {
    std::string method{"GET"};
    std::string url;
    std::map<std::string, std::string> headers;
    std::string body;
    int connectTimeoutMs{8000};
    int transferTimeoutMs{45000};
    bool followRedirects{true};
    int maxRedirects{5};
};

struct HttpResponse {
    int statusCode{0};
    std::map<std::string, std::string> headers;
    std::string body;
    std::string finalUrl;
    int elapsedMs{0};
};

class IHttpClient {
public:
    virtual ~IHttpClient() = default;
    IHttpClient(const IHttpClient&) = delete;
    IHttpClient& operator=(const IHttpClient&) = delete;

    virtual Result<HttpResponse> execute(const HttpRequest& request,
                                         const CancelToken& cancelToken) = 0;

protected:
    IHttpClient() = default;
};

} // namespace dailycard::pal
