#pragma once

#include "dailycard/pal/i_http_client.hpp"

namespace dailycard::infra {

class CprHttpClient final : public pal::IHttpClient {
public:
    CprHttpClient() = default;
    ~CprHttpClient() override = default;

    Result<pal::HttpResponse> execute(const pal::HttpRequest& request,
                                      const CancelToken& cancelToken) override;
};

} // namespace dailycard::infra
