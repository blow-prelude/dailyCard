#pragma once

#include "dailycard/pal/i_http_client.hpp"
#include "dailycard/pal/i_logger.hpp"
#include "dailycard/ports/i_gateways.hpp"
#include <cstddef>
#include <memory>
#include <string_view>

namespace dailycard::gateway {

class LexborContentExtractor final : public ports::IContentExtractor {
public:
    static constexpr std::size_t kMinExtractedCodePoints = 80;
    static constexpr std::size_t kMaxRawHtmlBytes = 2U * 1024U * 1024U;

    LexborContentExtractor(std::shared_ptr<pal::IHttpClient> httpClient,
                           std::shared_ptr<pal::ILogger> logger = nullptr);
    ~LexborContentExtractor() override = default;

    Result<ports::CleanWebDocument> fetchAndExtract(const std::string& url,
                                                    std::size_t maxChars,
                                                    const CancelToken& cancelToken) override;

    static Result<ports::CleanWebDocument> extractFromHtml(const std::string& sourceUrl,
                                                           std::string_view htmlBytes,
                                                           std::size_t maxChars);

private:
    std::shared_ptr<pal::IHttpClient> httpClient_;
    std::shared_ptr<pal::ILogger> logger_;
};

} // namespace dailycard::gateway
