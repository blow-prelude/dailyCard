#pragma once

#include "dailycard/common/result.hpp"
#include "dailycard/domain/entities.hpp"
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace dailycard::ports {

struct ConsumeFrontSpec {
    std::string expectedCardId;
    domain::ConsumeReason reason{domain::ConsumeReason::CheckedIn};
    std::string cycleId;
    std::string consumedAtIso;
    bool recordCycleCheckIn{false};
};

class ICardRepository {
public:
    virtual ~ICardRepository() = default;
    ICardRepository(const ICardRepository&) = delete;
    ICardRepository& operator=(const ICardRepository&) = delete;

    virtual Result<std::optional<domain::Card>> peekFrontCard() = 0;
    virtual VoidResult consumeFrontCardAtomic(const ConsumeFrontSpec& spec) = 0;
    virtual VoidResult restoreCardToFront(const std::string& cardId) = 0;
    virtual Result<std::size_t> countBufferedCards() = 0;
    virtual Result<std::size_t> countConsumedCards() = 0;
    virtual VoidResult appendCardGroups(const std::vector<domain::CardGroup>& groups) = 0;
    virtual Result<std::vector<domain::HistoryItem>> queryHistory(
        const domain::HistoryFilter& filter) = 0;
    virtual Result<std::vector<domain::TopicFingerprint>> listAllTopicFingerprints() = 0;

protected:
    ICardRepository() = default;
};

class ICheckInRepository {
public:
    virtual ~ICheckInRepository() = default;
    ICheckInRepository(const ICheckInRepository&) = delete;
    ICheckInRepository& operator=(const ICheckInRepository&) = delete;

    virtual Result<bool> isCycleCheckedIn(const std::string& cycleId) = 0;
    virtual VoidResult markCycleCheckedIn(const std::string& cycleId,
                                          const std::string& checkedAtIso) = 0;
    virtual Result<int> countTotalCheckedCycles() = 0;
    virtual Result<std::optional<std::string>> getLatestCheckedCycleId() = 0;
    virtual Result<std::optional<std::string>> getLastObservedCycleId() = 0;
    virtual VoidResult setLastObservedCycleId(const std::string& cycleId) = 0;

protected:
    ICheckInRepository() = default;
};

class IConfigRepository {
public:
    virtual ~IConfigRepository() = default;
    IConfigRepository(const IConfigRepository&) = delete;
    IConfigRepository& operator=(const IConfigRepository&) = delete;

    virtual Result<domain::AppSettings> loadSettings() = 0;
    virtual VoidResult saveSettings(const domain::AppSettings& settings) = 0;

protected:
    IConfigRepository() = default;
};

class IPromptStore {
public:
    virtual ~IPromptStore() = default;
    IPromptStore(const IPromptStore&) = delete;
    IPromptStore& operator=(const IPromptStore&) = delete;

    virtual Result<domain::PromptCatalog> loadCatalog() = 0;
    virtual Result<domain::PromptTemplate> loadActivePrompt() = 0;
    virtual Result<domain::PromptCatalog> selectActiveTemplate(const std::string& id) = 0;
    virtual Result<domain::PromptCatalog> createCustomTemplate(const std::string& name,
                                                               const std::string& content,
                                                               bool setActive) = 0;
    virtual Result<domain::PromptCatalog> updateCustomTemplate(const std::string& id,
                                                               const std::string& name,
                                                               const std::string& content) = 0;
    virtual Result<domain::PromptCatalog> deleteCustomTemplate(const std::string& id) = 0;

protected:
    IPromptStore() = default;
};

class ISeedCardLoader {
public:
    virtual ~ISeedCardLoader() = default;
    ISeedCardLoader(const ISeedCardLoader&) = delete;
    ISeedCardLoader& operator=(const ISeedCardLoader&) = delete;

    virtual Result<std::vector<domain::CardGroup>> loadSeedGroups() = 0;

protected:
    ISeedCardLoader() = default;
};

} // namespace dailycard::ports
