#pragma once

#include "dailycard/pal/i_http_client.hpp"
#include "dailycard/pal/i_logger.hpp"
#include "dailycard/ports/i_gateways.hpp"
#include <chrono>
#include <memory>
#include <string>
#include <string_view>

namespace dailycard::gateway {

class AnthropicLlmClient final : public ports::ILlmClient {
public:
    AnthropicLlmClient(
        std::shared_ptr<pal::IHttpClient> httpClient,
        std::shared_ptr<pal::ILogger> logger = nullptr,
        std::chrono::milliseconds retryBackoff = std::chrono::milliseconds(1500));
    ~AnthropicLlmClient() override = default;

    Result<domain::ConnectionTestReport> testConnection(
        const domain::LlmConfig& cfg, const CancelToken& cancelToken) override;

    Result<std::vector<domain::SearchTopicPlan>> planTopics(
        const domain::LlmConfig& cfg,
        const std::string& promptTemplate,
        const std::vector<domain::TopicFingerprint>& excludedFingerprints,
        const CancelToken& cancelToken) override;

    Result<std::vector<domain::CardGroup>> synthesizeGroups(
        const domain::LlmConfig& cfg,
        const std::string& promptTemplate,
        const std::vector<ports::TopicEvidenceBundle>& evidenceBundles,
        const std::vector<domain::TopicFingerprint>& excludedFingerprints,
        const CancelToken& cancelToken) override;

    static Result<std::string> normalizeMessagesEndpoint(std::string_view rawBaseUrl);

private:
    Result<pal::HttpResponse> postMessagesJson(const domain::LlmConfig& cfg,
                                               const std::string& requestBodyJson,
                                               int transferTimeoutMs,
                                               const CancelToken& cancelToken);

    std::shared_ptr<pal::IHttpClient> httpClient_;
    std::shared_ptr<pal::ILogger> logger_;
    std::chrono::milliseconds retryBackoff_;
};

} // namespace dailycard::gateway
