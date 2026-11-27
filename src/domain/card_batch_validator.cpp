#include "domain/card_batch_validator.hpp"

#include "dailycard/domain/card_text_policy.hpp"
#include <set>
#include <string>

namespace dailycard::domain {

Result<std::vector<CardGroup>> CardBatchValidator::validateAndNormalizeBatch(
    const std::vector<CardGroup>& rawGroups,
    const std::vector<ports::TopicEvidenceBundle>& evidenceBundles,
    const std::vector<TopicFingerprint>& excludedFingerprints) {
    if (evidenceBundles.size() != kExpectedGroupCount) {
        return fail(ErrorCode::ContentValidationFailed,
                    "CardBatchValidator",
                    "Expected exactly 3 topic evidence bundles");
    }
    if (rawGroups.size() != kExpectedGroupCount) {
        return fail(ErrorCode::ContentValidationFailed,
                    "CardBatchValidator",
                    "Expected exactly 3 synthesized card groups, got " +
                        std::to_string(rawGroups.size()));
    }

    std::set<std::string> excludedTopicKeys;
    std::set<std::string> excludedTitles;
    for (const auto& fp : excludedFingerprints) {
        const auto nk = CardTextPolicy::normalizeFingerprintKey(fp.topicKey);
        if (!nk.empty()) {
            excludedTopicKeys.insert(nk);
        }
        const auto nt = CardTextPolicy::normalizeFingerprintKey(fp.title);
        if (!nt.empty()) {
            excludedTitles.insert(nt);
        }
    }

    std::set<std::string> seenGroupIds;
    std::set<std::string> seenCardIds;
    std::set<std::string> crossGroupTopicKeys;
    std::set<std::string> batchTitles;

    std::vector<CardGroup> normalizedGroups;
    normalizedGroups.reserve(kExpectedGroupCount);

    for (std::size_t g = 0; g < kExpectedGroupCount; ++g) {
        const auto& bundle = evidenceBundles[g];
        if (bundle.documents.empty()) {
            return fail(ErrorCode::ContentValidationFailed,
                        "CardBatchValidator",
                        "Evidence bundle for group " + std::to_string(g + 1) + " is empty");
        }

        std::set<std::string> allowedSourceUrls;
        for (const auto& doc : bundle.documents) {
            const auto u = CardTextPolicy::trimAsciiWhitespace(doc.url);
            if (!u.empty()) {
                allowedSourceUrls.insert(u);
            }
        }
        if (allowedSourceUrls.empty()) {
            return fail(ErrorCode::ContentValidationFailed,
                        "CardBatchValidator",
                        "Evidence bundle for group " + std::to_string(g + 1) + " has no valid URL");
        }

        const auto& rawGroup = rawGroups[g];
        CardGroup cleanGroup;
        cleanGroup.groupId = CardTextPolicy::trimAsciiWhitespace(rawGroup.groupId);
        cleanGroup.domain = CardTextPolicy::trimAsciiWhitespace(rawGroup.domain);
        if (cleanGroup.groupId.empty() || cleanGroup.domain.empty()) {
            return fail(ErrorCode::ContentValidationFailed,
                        "CardBatchValidator",
                        "CardGroup groupId and domain must not be empty");
        }
        if (!seenGroupIds.insert(cleanGroup.groupId).second) {
            return fail(ErrorCode::ContentValidationFailed,
                        "CardBatchValidator",
                        "Duplicate groupId in synthesized batch: " + cleanGroup.groupId);
        }

        if (rawGroup.cards.size() != kExpectedCardsPerGroup) {
            return fail(ErrorCode::ContentValidationFailed,
                        "CardBatchValidator",
                        "Each CardGroup must contain exactly 3 progressive cards");
        }

        std::set<std::string> currentGroupTopicKeys;
        cleanGroup.cards.reserve(kExpectedCardsPerGroup);

        for (std::size_t s = 0; s < kExpectedCardsPerGroup; ++s) {
            const auto& rawCard = rawGroup.cards[s];
            const int expectedStep = static_cast<int>(s + 1U);
            if (rawCard.stepIndex != expectedStep || rawCard.stepTotal != 3) {
                return fail(ErrorCode::ContentValidationFailed,
                            "CardBatchValidator",
                            "Card stepIndex must follow strict 1 -> 2 -> 3 progression");
            }

            Card cleanCard;
            cleanCard.id = CardTextPolicy::trimAsciiWhitespace(rawCard.id);
            cleanCard.groupId = cleanGroup.groupId;
            cleanCard.domain = CardTextPolicy::trimAsciiWhitespace(rawCard.domain).empty()
                                   ? cleanGroup.domain
                                   : CardTextPolicy::trimAsciiWhitespace(rawCard.domain);
            cleanCard.stepIndex = expectedStep;
            cleanCard.stepTotal = 3;
            cleanCard.title = CardTextPolicy::trimAsciiWhitespace(rawCard.title);
            cleanCard.body = CardTextPolicy::trimAsciiWhitespace(rawCard.body);
            cleanCard.topicKey = CardTextPolicy::trimAsciiWhitespace(rawCard.topicKey);
            cleanCard.sourceUrl = CardTextPolicy::trimAsciiWhitespace(rawCard.sourceUrl);

            if (cleanCard.id.empty() || cleanCard.topicKey.empty()) {
                return fail(ErrorCode::ContentValidationFailed,
                            "CardBatchValidator",
                            "Card id and topicKey must not be empty");
            }
            if (!seenCardIds.insert(cleanCard.id).second) {
                return fail(ErrorCode::ContentValidationFailed,
                            "CardBatchValidator",
                            "Duplicate card id in synthesized batch: " + cleanCard.id);
            }

            auto bodyLenRes = CardTextPolicy::validateTitleAndBody(
                cleanCard.title,
                cleanCard.body,
                ErrorCode::ContentValidationFailed,
                "CardBatchValidator");
            if (!bodyLenRes) {
                return Unexpected(bodyLenRes.error());
            }
            cleanCard.charCount = *bodyLenRes;

            if (cleanCard.sourceUrl.empty() ||
                allowedSourceUrls.find(cleanCard.sourceUrl) == allowedSourceUrls.end()) {
                return fail(ErrorCode::ContentValidationFailed,
                            "CardBatchValidator",
                            "Card sourceUrl is missing or does not belong to extracted evidence "
                            "for group " +
                                std::to_string(g + 1) + ": " + cleanCard.sourceUrl);
            }

            std::string normTopic = CardTextPolicy::normalizeFingerprintKey(cleanCard.topicKey);
            const std::string normTitle = CardTextPolicy::normalizeFingerprintKey(cleanCard.title);
            if (normTopic.empty() || normTitle.empty()) {
                return fail(ErrorCode::ContentValidationFailed,
                            "CardBatchValidator",
                            "Normalized topicKey/title must not be empty");
            }

            if (excludedTopicKeys.count(normTopic) > 0 || excludedTitles.count(normTitle) > 0) {
                return fail(ErrorCode::ContentValidationFailed,
                            "CardBatchValidator",
                            "Card collides with excluded historical/buffered fingerprint: " +
                                cleanCard.topicKey);
            }
            if (crossGroupTopicKeys.count(normTopic) > 0 ||
                !batchTitles.insert(normTitle).second) {
                return fail(ErrorCode::ContentValidationFailed,
                            "CardBatchValidator",
                            "Duplicate topicKey across groups or duplicate title in batch: " +
                                cleanCard.topicKey);
            }

            // If the LLM assigned the group's shared topicKey to multiple progressive steps
            // of the SAME group (with distinct titles), qualify with step index cleanly.
            if (!currentGroupTopicKeys.insert(normTopic).second) {
                cleanCard.topicKey += ".step" + std::to_string(expectedStep);
                normTopic = CardTextPolicy::normalizeFingerprintKey(cleanCard.topicKey);
                if (excludedTopicKeys.count(normTopic) > 0 ||
                    !currentGroupTopicKeys.insert(normTopic).second) {
                    return fail(ErrorCode::ContentValidationFailed,
                                "CardBatchValidator",
                                "Duplicate topicKey within group after step qualification: " +
                                    cleanCard.topicKey);
                }
            }

            cleanGroup.cards.push_back(std::move(cleanCard));
        }

        crossGroupTopicKeys.insert(currentGroupTopicKeys.begin(), currentGroupTopicKeys.end());
        normalizedGroups.push_back(std::move(cleanGroup));
    }

    return normalizedGroups;
}

} // namespace dailycard::domain
