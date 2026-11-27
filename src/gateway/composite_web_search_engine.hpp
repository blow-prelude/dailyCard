#pragma once

#include "dailycard/pal/i_http_client.hpp"
#include "dailycard/pal/i_logger.hpp"
#include "dailycard/ports/i_gateways.hpp"
#include <memory>
#include <string>
#include <string_view>

namespace dailycard::gateway {

class CompositeWebSearchEngine final : public ports::IWebSearchEngine {
public:
    CompositeWebSearchEngine(std::shared_ptr<pal::IHttpClient> httpClient,
                             std::shared_ptr<pal::ILogger> logger = nullptr);
    ~CompositeWebSearchEngine() override = default;

    Result<std::vector<ports::WebSearchHit>> search(const std::string& query,
                                                    const domain::SearchConfig& searchCfg,
                                                    std::size_t maxHits,
                                                    const CancelToken& cancelToken) override;

    static int scoreDomainAuthority(std::string_view url);
    static bool isBlacklistedUrl(std::string_view url);
    static std::string decodeDuckDuckGoTargetUrl(std::string_view rawHref);
    static std::string decodeBingTargetUrl(std::string_view rawHref);

private:
    Result<std::vector<ports::WebSearchHit>> searchViaSearxng(
        const std::string& baseUrl,
        const std::string& encodedQuery,
        const CancelToken& cancelToken);

    Result<std::vector<ports::WebSearchHit>> searchViaDuckDuckGoHtml(
        const std::string& encodedQuery,
        const CancelToken& cancelToken);

    Result<std::vector<ports::WebSearchHit>> searchViaBingHtml(
        const std::string& encodedQuery,
        const CancelToken& cancelToken);

    void logInfo(std::string_view msg) const noexcept;
    void logWarn(std::string_view msg) const noexcept;

    std::shared_ptr<pal::IHttpClient> httpClient_;
    std::shared_ptr<pal::ILogger> logger_;
};

} // namespace dailycard::gateway
