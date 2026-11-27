#pragma once

#include "dailycard/common/cancel_token.hpp"
#include "dailycard/common/result.hpp"
#include "dailycard/domain/entities.hpp"
#include "dailycard/pal/i_logger.hpp"
#include "dailycard/ports/i_gateways.hpp"
#include "dailycard/ports/i_repositories.hpp"
#include <cstddef>
#include <functional>
#include <memory>
#include <string_view>

namespace dailycard::domain {

class CuratorPipeline {
public:
    static constexpr std::size_t kRequiredTopicCount = 3;
    static constexpr std::size_t kMaxDocsPerTopic = 2;
    static constexpr std::size_t kMaxHitsPerQuery = 6;
    static constexpr std::size_t kMaxExtractChars = 2400;

    using StageProgressFn = std::function<void(std::string_view stageMessage)>;

    CuratorPipeline(std::shared_ptr<ports::ICardRepository> cardRepo,
                    std::shared_ptr<ports::IPromptStore> promptStore,
                    std::shared_ptr<ports::ILlmClient> llmClient,
                    std::shared_ptr<ports::IWebSearchEngine> searchEngine,
                    std::shared_ptr<ports::IContentExtractor> contentExtractor,
                    std::shared_ptr<pal::ILogger> logger);

    VoidResult runBatch(const AppSettings& settings,
                        const CancelToken& cancelToken,
                        StageProgressFn onStageProgress = {});

private:
    void logInfo(std::string_view msg) const noexcept;
    void logWarn(std::string_view msg) const noexcept;

    std::shared_ptr<ports::ICardRepository> cardRepo_;
    std::shared_ptr<ports::IPromptStore> promptStore_;
    std::shared_ptr<ports::ILlmClient> llmClient_;
    std::shared_ptr<ports::IWebSearchEngine> searchEngine_;
    std::shared_ptr<ports::IContentExtractor> contentExtractor_;
    std::shared_ptr<pal::ILogger> logger_;
};

} // namespace dailycard::domain
