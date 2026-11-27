#pragma once

#include "dailycard/common/cancel_token.hpp"
#include "dailycard/common/result.hpp"
#include "dailycard/domain/entities.hpp"
#include <memory>
#include <string>
#include <vector>

namespace dailycard::domain {

class IDomainEventListener {
public:
    virtual ~IDomainEventListener() = default;
    virtual void onDomainSnapshotUpdated(const DomainSnapshot& snapshot) = 0;
    virtual void onDailyCycleRollover(const DomainSnapshot& snapshot) = 0;
};

class IDailyCardService {
public:
    virtual ~IDailyCardService() = default;
    IDailyCardService(const IDailyCardService&) = delete;
    IDailyCardService& operator=(const IDailyCardService&) = delete;

    virtual VoidResult initialize() = 0;
    virtual Result<DomainSnapshot> getSnapshot() const = 0;

    virtual Result<DomainSnapshot> markCardKnown(const std::string& cardId) = 0;
    virtual Result<DomainSnapshot> consumeCardWithCheckIn(const std::string& cardId) = 0;

    virtual Result<DomainSnapshot> triggerReplenish() = 0;
    virtual void subscribeEvents(std::shared_ptr<IDomainEventListener> listener) = 0;

protected:
    IDailyCardService() = default;
};

class ISettingsService {
public:
    virtual ~ISettingsService() = default;
    ISettingsService(const ISettingsService&) = delete;
    ISettingsService& operator=(const ISettingsService&) = delete;

    virtual Result<AppSettings> getSettings() const = 0;
    virtual Result<AppSettings> saveSettings(const AppSettings& settings) = 0;
    virtual Result<ConnectionTestReport> testConnection(const LlmConfig& config,
                                                        const CancelToken& cancelToken) = 0;

protected:
    ISettingsService() = default;
};

class IPromptService {
public:
    virtual ~IPromptService() = default;
    IPromptService(const IPromptService&) = delete;
    IPromptService& operator=(const IPromptService&) = delete;

    virtual Result<PromptCatalog> getCatalog() const = 0;
    virtual Result<PromptCatalog> selectTemplate(const std::string& id) = 0;
    virtual Result<PromptCatalog> createTemplate(const std::string& name,
                                                 const std::string& content,
                                                 bool setActive) = 0;
    virtual Result<PromptCatalog> updateTemplate(const std::string& id,
                                                 const std::string& name,
                                                 const std::string& content) = 0;
    virtual Result<PromptCatalog> deleteTemplate(const std::string& id) = 0;

protected:
    IPromptService() = default;
};

class IHistoryService {
public:
    virtual ~IHistoryService() = default;
    IHistoryService(const IHistoryService&) = delete;
    IHistoryService& operator=(const IHistoryService&) = delete;

    virtual Result<std::vector<HistoryItem>> listHistory(const HistoryFilter& filter) const = 0;
    virtual Result<DomainSnapshot> restoreCard(const std::string& cardId) = 0;

protected:
    IHistoryService() = default;
};

} // namespace dailycard::domain
