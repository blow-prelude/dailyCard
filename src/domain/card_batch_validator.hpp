#pragma once

#include "dailycard/common/result.hpp"
#include "dailycard/domain/entities.hpp"
#include "dailycard/ports/i_gateways.hpp"
#include <vector>

namespace dailycard::domain {

class CardBatchValidator {
public:
    static constexpr std::size_t kExpectedGroupCount = 3;
    static constexpr std::size_t kExpectedCardsPerGroup = 3;

    static Result<std::vector<CardGroup>> validateAndNormalizeBatch(
        const std::vector<CardGroup>& rawGroups,
        const std::vector<ports::TopicEvidenceBundle>& evidenceBundles,
        const std::vector<TopicFingerprint>& excludedFingerprints);
};

} // namespace dailycard::domain
