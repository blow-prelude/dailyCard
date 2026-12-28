#pragma once

#include "dailycard/pal/i_http_client.hpp"

namespace dailycard::platform::win32 {

// Anonymous web search and document downloads only. Model requests use a separate client.
class WebClient final : public pal::IHttpClient {
public:
    Result<pal::HttpResponse> execute(const pal::HttpRequest& request,
                                      const CancelToken& cancelToken) override;
};

} // namespace dailycard::platform::win32
