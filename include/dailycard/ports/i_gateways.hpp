#pragma once

#include "dailycard/common/cancel_token.hpp"
#include "dailycard/common/result.hpp"
#include "dailycard/domain/entities.hpp"
#include <cstddef>
#include <string>
#include <vector>

namespace dailycard::ports {

struct WebSearchHit {
    std::string title;
    std::string url;
    std::string snippet;
    int authorityWeight{0};
};

struct CleanWebDocument {
    std::string url;
    std::string title;
    std::string content;
};

struct TopicEvidenceBundle {
    domain::SearchTopicPlan topic;
    std::vector<CleanWebDocument> documents;
};

class IWebSearchEngine {
public:
    virtual ~IWebSearchEngine() = default;
    IWebSearchEngine(const IWebSearchEngine&) = delete;
    IWebSearchEngine& operator=(const IWebSearchEngine&) = delete;

    virtual Result<std::vector<WebSearchHit>> search(const std::string& query,
                                                     const domain::SearchConfig& searchCfg,
                                                     std::size_t maxHits,
                                                     const CancelToken& cancelToken) = 0;

protected:
    IWebSearchEngine() = default;
};

class IContentExtractor {
public:
    virtual ~IContentExtractor() = default;
    IContentExtractor(const IContentExtractor&) = delete;
    IContentExtractor& operator=(const IContentExtractor&) = delete;

    virtual Result<CleanWebDocument> fetchAndExtract(const std::string& url,
                                                     std::size_t maxChars,
                                                     const CancelToken& cancelToken) = 0;

protected:
    IContentExtractor() = default;
};

class ILlmClient {
public:
    virtual ~ILlmClient() = default;
    ILlmClient(const ILlmClient&) = delete;
    ILlmClient& operator=(const ILlmClient&) = delete;

    virtual Result<domain::ConnectionTestReport> testConnection(
        const domain::LlmConfig& cfg, const CancelToken& cancelToken) = 0;

    virtual Result<std::vector<domain::SearchTopicPlan>> planTopics(
        const domain::LlmConfig& cfg,
        const std::string& promptTemplate,
        const std::vector<domain::TopicFingerprint>& excludedFingerprints,
        const CancelToken& cancelToken) = 0;

    virtual Result<std::vector<domain::CardGroup>> synthesizeGroups(
        const domain::LlmConfig& cfg,
        const std::string& promptTemplate,
        const std::vector<TopicEvidenceBundle>& evidenceBundles,
        const std::vector<domain::TopicFingerprint>& excludedFingerprints,
        const CancelToken& cancelToken) = 0;

protected:
    ILlmClient() = default;
};

} // namespace dailycard::ports
