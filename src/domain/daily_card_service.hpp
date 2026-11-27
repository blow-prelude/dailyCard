#pragma once

#include "dailycard/common/cancel_token.hpp"
#include "dailycard/common/i_clock.hpp"
#include "dailycard/domain/services.hpp"
#include "dailycard/pal/i_logger.hpp"
#include "dailycard/pal/i_task_scheduler.hpp"
#include "dailycard/ports/i_gateways.hpp"
#include "dailycard/ports/i_repositories.hpp"
#include "domain/curator_pipeline.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace dailycard::domain {

class DailyCardService final : public IDailyCardService,
                               public std::enable_shared_from_this<DailyCardService> {
public:
    static constexpr std::size_t kBufferLowWatermark = 9;

    DailyCardService(std::shared_ptr<ports::ICardRepository> cardRepo,
                     std::shared_ptr<ports::ICheckInRepository> checkInRepo,
                     std::shared_ptr<ports::IConfigRepository> configRepo,
                     std::shared_ptr<ports::ISeedCardLoader> seedLoader,
                     std::shared_ptr<CuratorPipeline> curatorPipeline,
                     std::shared_ptr<IClock> clock,
                     std::shared_ptr<pal::ITaskScheduler> scheduler,
                     std::shared_ptr<pal::ILogger> logger,
                     CancelToken appCancelToken = {},
                     std::chrono::milliseconds cyclePollInterval = std::chrono::seconds(15));
    ~DailyCardService() override;

    VoidResult initialize() override;
    Result<DomainSnapshot> getSnapshot() const override;

    Result<DomainSnapshot> markCardKnown(const std::string& cardId) override;
    Result<DomainSnapshot> consumeCardWithCheckIn(const std::string& cardId) override;

    Result<DomainSnapshot> triggerReplenish() override;
    void subscribeEvents(std::shared_ptr<IDomainEventListener> listener) override;

    // Cross-service domain coordination hooks (invoked by SettingsService / PromptService / HistoryService)
    VoidResult onSettingsUpdated(const AppSettings& updatedSettings);
    Result<DomainSnapshot> onHistoryCardRestored();
    void checkLowWatermark();
    void inspectCycleRollover();

private:
    Result<DomainSnapshot> consumeCardInternal(const std::string& cardId,
                                               ConsumeReason reason,
                                               bool recordCycleCheckIn);
    Result<DomainSnapshot> captureSnapshotLocked() const;
    void notifySnapshotUpdated(const DomainSnapshot& snapshot);
    void notifyCycleRollover(const DomainSnapshot& snapshot);
    void maybeTriggerReplenish(bool manualForce);
    void runReplenishWorker();

    std::shared_ptr<ports::ICardRepository> cardRepo_;
    std::shared_ptr<ports::ICheckInRepository> checkInRepo_;
    std::shared_ptr<ports::IConfigRepository> configRepo_;
    std::shared_ptr<ports::ISeedCardLoader> seedLoader_;
    std::shared_ptr<CuratorPipeline> curatorPipeline_;
    std::shared_ptr<IClock> clock_;
    std::shared_ptr<pal::ITaskScheduler> scheduler_;
    std::shared_ptr<pal::ILogger> logger_;
    CancelToken appCancelToken_;
    std::chrono::milliseconds cyclePollInterval_;

    mutable std::mutex stateMutex_;
    mutable std::uint64_t domainRevision_{0};
    std::string activeCycleId_;
    std::optional<std::string> replenishStage_;
    std::optional<std::string> lastSyncError_;
    std::vector<std::weak_ptr<IDomainEventListener>> listeners_;
    pal::TimerTaskId rolloverTimerId_{0};
    bool initialized_{false};

    std::atomic<bool> isReplenishing_{false};
};

class SettingsService final : public ISettingsService {
public:
    SettingsService(std::shared_ptr<ports::IConfigRepository> configRepo,
                    std::shared_ptr<ports::ILlmClient> llmClient,
                    std::shared_ptr<DailyCardService> dailyCardService);
    ~SettingsService() override = default;

    Result<AppSettings> getSettings() const override;
    Result<AppSettings> saveSettings(const AppSettings& settings) override;
    Result<ConnectionTestReport> testConnection(const LlmConfig& config,
                                                const CancelToken& cancelToken) override;

private:
    std::shared_ptr<ports::IConfigRepository> configRepo_;
    std::shared_ptr<ports::ILlmClient> llmClient_;
    std::shared_ptr<DailyCardService> dailyCardService_;
};

class PromptService final : public IPromptService {
public:
    static constexpr std::size_t kMaxPromptNameCodePoints = 40;
    static constexpr std::size_t kMinPromptCodePoints = 50;
    static constexpr std::size_t kMaxPromptCodePoints = 8000;

    PromptService(std::shared_ptr<ports::IPromptStore> promptStore,
                  std::shared_ptr<DailyCardService> dailyCardService = nullptr);
    ~PromptService() override = default;

    Result<PromptCatalog> getCatalog() const override;
    Result<PromptCatalog> selectTemplate(const std::string& id) override;
    Result<PromptCatalog> createTemplate(const std::string& name,
                                         const std::string& content,
                                         bool setActive) override;
    Result<PromptCatalog> updateTemplate(const std::string& id,
                                         const std::string& name,
                                         const std::string& content) override;
    Result<PromptCatalog> deleteTemplate(const std::string& id) override;

private:
    std::shared_ptr<ports::IPromptStore> promptStore_;
    std::shared_ptr<DailyCardService> dailyCardService_;
};

class HistoryService final : public IHistoryService {
public:
    HistoryService(std::shared_ptr<ports::ICardRepository> cardRepo,
                   std::shared_ptr<DailyCardService> dailyCardService);
    ~HistoryService() override = default;

    Result<std::vector<HistoryItem>> listHistory(const HistoryFilter& filter) const override;
    Result<DomainSnapshot> restoreCard(const std::string& cardId) override;

private:
    std::shared_ptr<ports::ICardRepository> cardRepo_;
    std::shared_ptr<DailyCardService> dailyCardService_;
};

} // namespace dailycard::domain
