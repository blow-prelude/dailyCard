#include "domain/curator_pipeline.hpp"

#include "dailycard/domain/card_text_policy.hpp"
#include "domain/card_batch_validator.hpp"
#include <algorithm>
#include <chrono>
#include <future>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace dailycard::domain {

CuratorPipeline::CuratorPipeline(std::shared_ptr<ports::ICardRepository> cardRepo,
                                 std::shared_ptr<ports::IPromptStore> promptStore,
                                 std::shared_ptr<ports::ILlmClient> llmClient,
                                 std::shared_ptr<ports::IWebSearchEngine> searchEngine,
                                 std::shared_ptr<ports::IContentExtractor> contentExtractor,
                                 std::shared_ptr<pal::ILogger> logger)
    : cardRepo_(std::move(cardRepo)),
      promptStore_(std::move(promptStore)),
      llmClient_(std::move(llmClient)),
      searchEngine_(std::move(searchEngine)),
      contentExtractor_(std::move(contentExtractor)),
      logger_(std::move(logger)) {}

void CuratorPipeline::logInfo(std::string_view msg) const noexcept {
    if (logger_ != nullptr) {
        logger_->log(pal::LogLevel::Info, "CuratorPipeline", msg);
    }
}

void CuratorPipeline::logWarn(std::string_view msg) const noexcept {
    if (logger_ != nullptr) {
        logger_->log(pal::LogLevel::Warn, "CuratorPipeline", msg);
    }
}

VoidResult CuratorPipeline::runBatch(const AppSettings& settings,
                                     const CancelToken& cancelToken,
                                     StageProgressFn onStageProgress) {
    if (cancelToken.isCancelled()) {
        return fail(ErrorCode::Cancelled, "CuratorPipeline", "Cancelled before pipeline start");
    }
    if (!settings.llm.isConfigured()) {
        return fail(ErrorCode::InvalidArgument,
                    "CuratorPipeline",
                    "LLM configuration is incomplete");
    }

    auto promptRes = promptStore_->loadActivePrompt();
    if (!promptRes) {
        return Unexpected(promptRes.error());
    }

    auto excludedRes = cardRepo_->listAllTopicFingerprints();
    if (!excludedRes) {
        return Unexpected(excludedRes.error());
    }

    if (onStageProgress) {
        onStageProgress("1/3 正在规划技术检索主题…");
    }
    logInfo("[Step 1/4] Planning candidate search topics with template '" + promptRes->id +
            "' (excluded fingerprints: " + std::to_string(excludedRes->size()) + ")");

    auto topicsRes = llmClient_->planTopics(
        settings.llm, promptRes->content, *excludedRes, cancelToken);
    if (!topicsRes) {
        return Unexpected(topicsRes.error());
    }
    if (topicsRes->size() < kRequiredTopicCount) {
        return fail(ErrorCode::LlmProtocolError,
                    "CuratorPipeline",
                    "planTopics returned fewer than 3 candidate topics");
    }

    if (onStageProgress) {
        onStageProgress("2/3 正在并发检索并提取权威技术文档…");
    }
    logInfo("[Step 2/4] Gathering authoritative web evidence in parallel across " +
            std::to_string(topicsRes->size()) + " planned topics");

    struct PerTopicGatherOutcome {
        SearchTopicPlan topic;
        std::vector<ports::CleanWebDocument> docs;
        bool hadSearchHits{false};
        bool cancelled{false};
    };

    auto gatherTopicEvidence = [this, &settings, &cancelToken](
                                   const SearchTopicPlan& topicPlan) -> PerTopicGatherOutcome {
        PerTopicGatherOutcome out;
        out.topic = topicPlan;

        if (cancelToken.isCancelled()) {
            out.cancelled = true;
            return out;
        }

        std::vector<ports::WebSearchHit> candidateHits;
        std::set<std::string> topicSeenUrls;
        std::size_t queriesRun = 0;

        for (const auto& rawQuery : topicPlan.searchQueries) {
            if (queriesRun >= 2U) {
                break;
            }
            const auto q = CardTextPolicy::trimAsciiWhitespace(rawQuery);
            if (q.empty()) {
                continue;
            }
            ++queriesRun;

            auto hitsRes =
                searchEngine_->search(q, settings.search, kMaxHitsPerQuery, cancelToken);
            if (!hitsRes) {
                if (hitsRes.error().code == ErrorCode::Cancelled) {
                    out.cancelled = true;
                    return out;
                }
                logWarn("Search query failed for '" + q + "': " + hitsRes.error().message);
                continue;
            }

            for (auto& hit : *hitsRes) {
                const auto cleanUrl = CardTextPolicy::trimAsciiWhitespace(hit.url);
                if (cleanUrl.empty() || !topicSeenUrls.insert(cleanUrl).second) {
                    continue;
                }
                hit.url = cleanUrl;
                candidateHits.push_back(std::move(hit));
            }
        }

        if (candidateHits.empty()) {
            logWarn("No search hits obtained for topic: " + topicPlan.focusSummary);
            return out;
        }
        out.hadSearchHits = true;

        std::stable_sort(candidateHits.begin(),
                         candidateHits.end(),
                         [](const ports::WebSearchHit& a, const ports::WebSearchHit& b) {
                             return a.authorityWeight > b.authorityWeight;
                         });

        // Gather up to 3 candidate docs so cross-topic URL deduplication still leaves >= 1..2 docs.
        constexpr std::size_t kPerTopicPreFetchCap = 3;
        for (const auto& hit : candidateHits) {
            if (out.docs.size() >= kPerTopicPreFetchCap) {
                break;
            }
            if (cancelToken.isCancelled()) {
                out.cancelled = true;
                return out;
            }

            auto docRes =
                contentExtractor_->fetchAndExtract(hit.url, kMaxExtractChars, cancelToken);
            if (!docRes) {
                if (docRes.error().code == ErrorCode::Cancelled) {
                    out.cancelled = true;
                    return out;
                }
                logWarn("Extraction failed for " + hit.url + ": " + docRes.error().message);
                continue;
            }

            auto extracted = std::move(*docRes);
            if (CardTextPolicy::trimAsciiWhitespace(extracted.content).empty()) {
                continue;
            }
            extracted.url = hit.url;
            logInfo("Extracted reference doc (" + std::to_string(extracted.content.size()) +
                    " bytes) from " + extracted.url);
            out.docs.push_back(std::move(extracted));
        }

        if (out.docs.empty()) {
            logWarn("All candidate URLs failed extraction for topic: " + topicPlan.focusSummary);
        }
        return out;
    };

    // Launch bounded parallel tasks (at most 4 planned topics)
    const std::size_t topicCap = std::min<std::size_t>(topicsRes->size(), 4U);
    std::vector<std::future<PerTopicGatherOutcome>> futures;
    futures.reserve(topicCap);
    for (std::size_t i = 0; i < topicCap; ++i) {
        futures.push_back(std::async(std::launch::async, gatherTopicEvidence, (*topicsRes)[i]));
    }

    std::vector<PerTopicGatherOutcome> outcomes;
    outcomes.reserve(topicCap);
    for (auto& fut : futures) {
        outcomes.push_back(fut.get());
    }

    std::vector<ports::TopicEvidenceBundle> evidenceBundles;
    evidenceBundles.reserve(kRequiredTopicCount);
    std::set<std::string> globalUsedUrls;
    bool anySearchHitFound = false;

    for (auto& outcome : outcomes) {
        if (outcome.cancelled || cancelToken.isCancelled()) {
            return fail(ErrorCode::Cancelled, "CuratorPipeline", "Cancelled during web gathering");
        }
        if (outcome.hadSearchHits) {
            anySearchHitFound = true;
        }
        if (evidenceBundles.size() >= kRequiredTopicCount) {
            continue;
        }

        ports::TopicEvidenceBundle bundle;
        bundle.topic = std::move(outcome.topic);
        for (auto& doc : outcome.docs) {
            if (bundle.documents.size() >= kMaxDocsPerTopic) {
                break;
            }
            if (globalUsedUrls.insert(doc.url).second) {
                bundle.documents.push_back(std::move(doc));
            }
        }
        if (!bundle.documents.empty()) {
            evidenceBundles.push_back(std::move(bundle));
        }
    }

    if (evidenceBundles.size() < kRequiredTopicCount) {
        return fail(anySearchHitFound ? ErrorCode::ExtractionFailed
                                      : ErrorCode::SearchEmptyResult,
                    "CuratorPipeline",
                    "Insufficient authoritative web evidence: only " +
                        std::to_string(evidenceBundles.size()) +
                        " of 3 required topics obtained verified documents");
    }

    if (onStageProgress) {
        onStageProgress("3/3 正在基于权威文档合成 3×3 递进卡片…");
    }
    logInfo("[Step 3/4] Synthesizing 3x3 progressive card groups from verified web evidence");

    std::string effectivePrompt = promptRes->content;
    Error lastValidationError{};

    auto synthesizeAndValidate = [&]() -> Result<std::vector<CardGroup>> {
        auto rawGroupsRes = llmClient_->synthesizeGroups(
            settings.llm, effectivePrompt, evidenceBundles, *excludedRes, cancelToken);
        if (!rawGroupsRes) {
            return Unexpected(rawGroupsRes.error());
        }

        const auto batchEpochMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                      std::chrono::system_clock::now().time_since_epoch())
                                      .count();
        const std::string idPrefix = "b" + std::to_string(batchEpochMs) + "-";
        auto namespacedGroups = std::move(*rawGroupsRes);
        for (auto& g : namespacedGroups) {
            if (!g.groupId.empty()) {
                g.groupId = idPrefix + g.groupId;
            }
            for (auto& c : g.cards) {
                if (!c.id.empty()) {
                    c.id = idPrefix + c.id;
                }
                c.groupId = g.groupId;
            }
        }

        return CardBatchValidator::validateAndNormalizeBatch(
            namespacedGroups, evidenceBundles, *excludedRes);
    };
    for (int synthAttempt = 0; synthAttempt < 2; ++synthAttempt) {
        auto validatedRes = synthesizeAndValidate();
        if (validatedRes) {
            logInfo("[Step 4/4] Validation passed; persisting 9 new cards to SQLite buffer");
            auto appendRes = cardRepo_->appendCardGroups(*validatedRes);
            if (!appendRes) {
                return Unexpected(appendRes.error());
            }
            logInfo("Successfully curated and appended 3 card groups (9 cards)");
            return VoidResult::ok();
        }

        lastValidationError = validatedRes.error();
        if (lastValidationError.code != ErrorCode::ContentValidationFailed) {
            return Unexpected(lastValidationError);
        }
        if (synthAttempt == 0 && !cancelToken.isCancelled()) {
            if (onStageProgress) {
                onStageProgress("3/3 正在自动修正单卡格式并重新合成…");
            }
            logWarn("Batch validation failed on attempt 1 (" + lastValidationError.message +
                    "), retrying synthesis once with strict correction hint...");
            effectivePrompt =
                promptRes->content +
                "\n\n【上一轮输出校验失败修正指令】上一轮生成因以下原因未通过硬校验：" +
                lastValidationError.message +
                "。请完整输出三组各三张递进卡片，正文不超过 160 字符，标题与主题互不重复，每张卡仅引用本组资料。";
        }
    }

    return Unexpected(lastValidationError);
}

} // namespace dailycard::domain
