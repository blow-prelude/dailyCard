#include "domain/daily_card_service.hpp"

#include "dailycard/domain/card_text_policy.hpp"
#include "domain/cycle_calculator.hpp"
#include <cctype>
#include <utility>

namespace dailycard::domain {

namespace {

bool startsWithIgnoreCase(std::string_view text, std::string_view prefix) noexcept {
    if (text.size() < prefix.size()) {
        return false;
    }
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(text[i])) !=
            std::tolower(static_cast<unsigned char>(prefix[i]))) {
            return false;
        }
    }
    return true;
}

bool isValidHttpsUrl(std::string_view url) noexcept {
    return startsWithIgnoreCase(url, "https://") && url.size() > 8U && url[8] != '/';
}

bool isValidHttpOrHttpsUrl(std::string_view url) noexcept {
    if (startsWithIgnoreCase(url, "https://")) {
        return url.size() > 8U && url[8] != '/';
    }
    if (startsWithIgnoreCase(url, "http://")) {
        return url.size() > 7U && url[7] != '/';
    }
    return false;
}

struct AtomicFlagGuard {
    std::atomic<bool>& flag;
    bool released{false};

    explicit AtomicFlagGuard(std::atomic<bool>& f) noexcept : flag(f) {}
    void releaseNow() noexcept {
        if (!released) {
            flag.store(false, std::memory_order_release);
            released = true;
        }
    }
    ~AtomicFlagGuard() { releaseNow(); }
};

} // namespace

DailyCardService::DailyCardService(std::shared_ptr<ports::ICardRepository> cardRepo,
                                   std::shared_ptr<ports::ICheckInRepository> checkInRepo,
                                   std::shared_ptr<ports::IConfigRepository> configRepo,
                                   std::shared_ptr<ports::ISeedCardLoader> seedLoader,
                                   std::shared_ptr<CuratorPipeline> curatorPipeline,
                                   std::shared_ptr<IClock> clock,
                                   std::shared_ptr<pal::ITaskScheduler> scheduler,
                                   std::shared_ptr<pal::ILogger> logger,
                                   CancelToken appCancelToken,
                                   std::chrono::milliseconds cyclePollInterval)
    : cardRepo_(std::move(cardRepo)),
      checkInRepo_(std::move(checkInRepo)),
      configRepo_(std::move(configRepo)),
      seedLoader_(std::move(seedLoader)),
      curatorPipeline_(std::move(curatorPipeline)),
      clock_(std::move(clock)),
      scheduler_(std::move(scheduler)),
      logger_(std::move(logger)),
      appCancelToken_(std::move(appCancelToken)),
      cyclePollInterval_(cyclePollInterval) {}

DailyCardService::~DailyCardService() {
    pal::TimerTaskId timerId = 0;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        timerId = rolloverTimerId_;
        rolloverTimerId_ = 0;
    }
    if (timerId != 0 && scheduler_ != nullptr) {
        scheduler_->cancelTimer(timerId);
    }
}

VoidResult DailyCardService::initialize() {
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (initialized_) {
            return VoidResult::ok();
        }
    }

    auto bufferedRes = cardRepo_->countBufferedCards();
    if (!bufferedRes) {
        return Unexpected(bufferedRes.error());
    }
    auto consumedRes = cardRepo_->countConsumedCards();
    if (!consumedRes) {
        return Unexpected(consumedRes.error());
    }

    if (*bufferedRes == 0U && *consumedRes == 0U) {
        auto seedsRes = seedLoader_->loadSeedGroups();
        if (!seedsRes) {
            return Unexpected(seedsRes.error());
        }
        auto appendRes = cardRepo_->appendCardGroups(*seedsRes);
        if (!appendRes) {
            return Unexpected(appendRes.error());
        }
    }

    auto settingsRes = configRepo_->loadSettings();
    if (!settingsRes) {
        return Unexpected(settingsRes.error());
    }

    auto candidateCycleRes = CycleCalculator::computeAnchorCycleId(
        clock_->localNow(), settingsRes->dailyResetTime);
    if (!candidateCycleRes) {
        return Unexpected(candidateCycleRes.error());
    }

    auto latestCheckedRes = checkInRepo_->getLatestCheckedCycleId();
    if (!latestCheckedRes) {
        return Unexpected(latestCheckedRes.error());
    }

    const std::string effectiveCycle = CycleCalculator::resolveEffectiveCycleId(
        *candidateCycleRes, *latestCheckedRes);

    auto saveObsRes = checkInRepo_->setLastObservedCycleId(effectiveCycle);
    if (!saveObsRes) {
        return Unexpected(saveObsRes.error());
    }

    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        activeCycleId_ = effectiveCycle;
        initialized_ = true;
        if (scheduler_ != nullptr && cyclePollInterval_.count() > 0) {
            std::weak_ptr<DailyCardService> weakSelf = shared_from_this();
            rolloverTimerId_ = scheduler_->scheduleEvery(cyclePollInterval_, [weakSelf]() {
                if (auto self = weakSelf.lock()) {
                    self->inspectCycleRollover();
                }
            });
        }
    }

    maybeTriggerReplenish(false);
    return VoidResult::ok();
}

Result<DomainSnapshot> DailyCardService::getSnapshot() const {
    std::lock_guard<std::mutex> lock(stateMutex_);
    return captureSnapshotLocked();
}

Result<DomainSnapshot> DailyCardService::markCardKnown(const std::string& cardId) {
    return consumeCardInternal(cardId, ConsumeReason::MarkedKnown, false);
}

Result<DomainSnapshot> DailyCardService::consumeCardWithCheckIn(const std::string& cardId) {
    return consumeCardInternal(cardId, ConsumeReason::CheckedIn, true);
}

Result<DomainSnapshot> DailyCardService::consumeCardInternal(const std::string& cardId,
                                                             ConsumeReason reason,
                                                             bool recordCycleCheckIn) {
    const auto trimmedId = CardTextPolicy::trimAsciiWhitespace(cardId);
    if (trimmedId.empty()) {
        return fail(ErrorCode::InvalidArgument,
                    "DailyCardService",
                    "cardId must not be empty");
    }

    DomainSnapshot snap;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        auto settingsRes = configRepo_->loadSettings();
        if (!settingsRes) {
            return Unexpected(settingsRes.error());
        }
        auto candidateCycleRes = CycleCalculator::computeAnchorCycleId(
            clock_->localNow(), settingsRes->dailyResetTime);
        if (!candidateCycleRes) {
            return Unexpected(candidateCycleRes.error());
        }
        auto latestCheckedRes = checkInRepo_->getLatestCheckedCycleId();
        if (!latestCheckedRes) {
            return Unexpected(latestCheckedRes.error());
        }
        activeCycleId_ = CycleCalculator::resolveEffectiveCycleId(
            *candidateCycleRes, *latestCheckedRes);

        ports::ConsumeFrontSpec spec;
        spec.expectedCardId = trimmedId;
        spec.reason = reason;
        spec.cycleId = activeCycleId_;
        spec.consumedAtIso = clock_->utcNowIso8601();
        spec.recordCycleCheckIn = recordCycleCheckIn;

        auto consumeRes = cardRepo_->consumeFrontCardAtomic(spec);
        if (!consumeRes) {
            return Unexpected(consumeRes.error());
        }

        auto snapRes = captureSnapshotLocked();
        if (!snapRes) {
            return Unexpected(snapRes.error());
        }
        snap = std::move(*snapRes);
    }

    notifySnapshotUpdated(snap);
    maybeTriggerReplenish(false);
    return snap;
}

Result<DomainSnapshot> DailyCardService::triggerReplenish() {
    maybeTriggerReplenish(true);
    std::lock_guard<std::mutex> lock(stateMutex_);
    return captureSnapshotLocked();
}

void DailyCardService::subscribeEvents(std::shared_ptr<IDomainEventListener> listener) {
    if (listener == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(stateMutex_);
    listeners_.push_back(listener);
}

VoidResult DailyCardService::onSettingsUpdated(const AppSettings& updatedSettings) {
    DomainSnapshot snap;
    bool triggerRolloverEvent = false;

    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        lastSyncError_.reset();

        auto candidateCycleRes = CycleCalculator::computeAnchorCycleId(
            clock_->localNow(), updatedSettings.dailyResetTime);
        if (!candidateCycleRes) {
            return Unexpected(candidateCycleRes.error());
        }
        auto latestCheckedRes = checkInRepo_->getLatestCheckedCycleId();
        if (!latestCheckedRes) {
            return Unexpected(latestCheckedRes.error());
        }

        const std::string prevCycle = activeCycleId_;
        const std::string effectiveCycle = CycleCalculator::resolveEffectiveCycleId(
            *candidateCycleRes, *latestCheckedRes);
        activeCycleId_ = effectiveCycle;

        auto setObsRes = checkInRepo_->setLastObservedCycleId(effectiveCycle);
        if (!setObsRes) {
            return Unexpected(setObsRes.error());
        }

        auto snapRes = captureSnapshotLocked();
        if (!snapRes) {
            return Unexpected(snapRes.error());
        }
        snap = std::move(*snapRes);
        triggerRolloverEvent =
            (!prevCycle.empty() && effectiveCycle > prevCycle && !snap.checkedInToday);
    }

    if (triggerRolloverEvent) {
        notifyCycleRollover(snap);
    } else {
        notifySnapshotUpdated(snap);
    }

    maybeTriggerReplenish(false);
    return VoidResult::ok();
}

Result<DomainSnapshot> DailyCardService::onHistoryCardRestored() {
    DomainSnapshot snap;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        auto snapRes = captureSnapshotLocked();
        if (!snapRes) {
            return Unexpected(snapRes.error());
        }
        snap = std::move(*snapRes);
    }
    notifySnapshotUpdated(snap);
    return snap;
}

void DailyCardService::checkLowWatermark() {
    maybeTriggerReplenish(false);
}

void DailyCardService::inspectCycleRollover() {
    if (appCancelToken_.isCancelled()) {
        return;
    }

    DomainSnapshot snap;
    bool rolledOverUnchecked = false;
    bool cycleChanged = false;

    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        auto settingsRes = configRepo_->loadSettings();
        if (!settingsRes) {
            return;
        }
        auto candidateCycleRes = CycleCalculator::computeAnchorCycleId(
            clock_->localNow(), settingsRes->dailyResetTime);
        if (!candidateCycleRes) {
            return;
        }
        auto latestCheckedRes = checkInRepo_->getLatestCheckedCycleId();
        if (!latestCheckedRes) {
            return;
        }
        auto lastObservedRes = checkInRepo_->getLastObservedCycleId();
        if (!lastObservedRes) {
            return;
        }

        const std::string baseline =
            lastObservedRes->has_value() ? **lastObservedRes : activeCycleId_;
        const std::string effectiveCycle = CycleCalculator::resolveEffectiveCycleId(
            *candidateCycleRes, *latestCheckedRes);

        if (!baseline.empty() && effectiveCycle > baseline) {
            activeCycleId_ = effectiveCycle;
            (void)checkInRepo_->setLastObservedCycleId(effectiveCycle);
            auto snapRes = captureSnapshotLocked();
            if (!snapRes) {
                return;
            }
            snap = std::move(*snapRes);
            cycleChanged = true;
            rolledOverUnchecked = !snap.checkedInToday;
        }
    }

    if (cycleChanged) {
        if (rolledOverUnchecked) {
            notifyCycleRollover(snap);
        } else {
            notifySnapshotUpdated(snap);
        }
        maybeTriggerReplenish(false);
    }
}

Result<DomainSnapshot> DailyCardService::captureSnapshotLocked() const {
    auto settingsRes = configRepo_->loadSettings();
    if (!settingsRes) {
        return Unexpected(settingsRes.error());
    }

    std::string cycle = activeCycleId_;
    if (cycle.empty()) {
        auto candidateRes = CycleCalculator::computeAnchorCycleId(
            clock_->localNow(), settingsRes->dailyResetTime);
        if (!candidateRes) {
            return Unexpected(candidateRes.error());
        }
        auto latestCheckedRes = checkInRepo_->getLatestCheckedCycleId();
        if (!latestCheckedRes) {
            return Unexpected(latestCheckedRes.error());
        }
        cycle = CycleCalculator::resolveEffectiveCycleId(*candidateRes, *latestCheckedRes);
    }

    auto checkedRes = checkInRepo_->isCycleCheckedIn(cycle);
    if (!checkedRes) {
        return Unexpected(checkedRes.error());
    }
    auto streakRes = checkInRepo_->countTotalCheckedCycles();
    if (!streakRes) {
        return Unexpected(streakRes.error());
    }
    auto frontRes = cardRepo_->peekFrontCard();
    if (!frontRes) {
        return Unexpected(frontRes.error());
    }
    auto bufferedRes = cardRepo_->countBufferedCards();
    if (!bufferedRes) {
        return Unexpected(bufferedRes.error());
    }
    auto consumedRes = cardRepo_->countConsumedCards();
    if (!consumedRes) {
        return Unexpected(consumedRes.error());
    }

    DomainSnapshot snap;
    snap.domainRevision = ++domainRevision_;
    snap.cycleId = cycle;
    snap.checkedInToday = *checkedRes;
    snap.currentCard = *frontRes;
    snap.bufferedCount = *bufferedRes;
    snap.learnedTotalCount = *consumedRes;
    snap.streakDays = *streakRes;
    snap.isReplenishing = isReplenishing_.load(std::memory_order_acquire);
    snap.replenishStage = snap.isReplenishing ? replenishStage_ : std::nullopt;
    snap.lastSyncError = lastSyncError_;
    snap.theme = settingsRes->theme;
    snap.dailyResetTime = settingsRes->dailyResetTime;

    if (snap.checkedInToday) {
        snap.pillState = PillVisualState::CheckedIn;
    } else if (snap.bufferedCount == 0U && !settingsRes->llm.isConfigured()) {
        snap.pillState = PillVisualState::Unconfigured;
    } else if (snap.bufferedCount == 0U && snap.lastSyncError.has_value()) {
        snap.pillState = PillVisualState::SyncError;
    } else {
        snap.pillState = PillVisualState::Unchecked;
    }

    return snap;
}

void DailyCardService::notifySnapshotUpdated(const DomainSnapshot& snapshot) {
    std::vector<std::shared_ptr<IDomainEventListener>> activeListeners;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        for (auto it = listeners_.begin(); it != listeners_.end();) {
            if (auto sp = it->lock()) {
                activeListeners.push_back(std::move(sp));
                ++it;
            } else {
                it = listeners_.erase(it);
            }
        }
    }
    for (const auto& listener : activeListeners) {
        listener->onDomainSnapshotUpdated(snapshot);
    }
}

void DailyCardService::notifyCycleRollover(const DomainSnapshot& snapshot) {
    std::vector<std::shared_ptr<IDomainEventListener>> activeListeners;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        for (auto it = listeners_.begin(); it != listeners_.end();) {
            if (auto sp = it->lock()) {
                activeListeners.push_back(std::move(sp));
                ++it;
            } else {
                it = listeners_.erase(it);
            }
        }
    }
    for (const auto& listener : activeListeners) {
        listener->onDailyCycleRollover(snapshot);
    }
}

void DailyCardService::maybeTriggerReplenish(bool manualForce) {
    if (appCancelToken_.isCancelled() || scheduler_ == nullptr || curatorPipeline_ == nullptr) {
        return;
    }

    auto settingsRes = configRepo_->loadSettings();
    if (!settingsRes || !settingsRes->llm.isConfigured()) {
        return;
    }

    auto bufferedRes = cardRepo_->countBufferedCards();
    if (!bufferedRes) {
        return;
    }
    if (!manualForce && *bufferedRes >= kBufferLowWatermark) {
        return;
    }

    bool expected = false;
    if (!isReplenishing_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return;
    }

    std::optional<DomainSnapshot> startSnap;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        lastSyncError_.reset();
        replenishStage_ = "正在启动后台抓取管线…";
        auto snapRes = captureSnapshotLocked();
        if (snapRes) {
            startSnap = std::move(*snapRes);
        }
    }
    if (startSnap.has_value()) {
        notifySnapshotUpdated(*startSnap);
    }

    std::weak_ptr<DailyCardService> weakSelf = shared_from_this();
    scheduler_->postBackground([weakSelf]() {
        if (auto self = weakSelf.lock()) {
            self->runReplenishWorker();
        }
    });
}

void DailyCardService::runReplenishWorker() {
    AtomicFlagGuard guard(isReplenishing_);

    if (appCancelToken_.isCancelled()) {
        return;
    }

    auto settingsRes = configRepo_->loadSettings();
    if (!settingsRes) {
        guard.releaseNow();
        std::optional<DomainSnapshot> errSnap;
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            lastSyncError_ = settingsRes.error().message;
            auto s = captureSnapshotLocked();
            if (s) {
                errSnap = std::move(*s);
            }
        }
        if (errSnap) {
            notifySnapshotUpdated(*errSnap);
        }
        return;
    }

    const auto batchRes = curatorPipeline_->runBatch(
        *settingsRes, appCancelToken_, [this](std::string_view stageMsg) {
            std::optional<DomainSnapshot> progressSnap;
            {
                std::lock_guard<std::mutex> lock(stateMutex_);
                replenishStage_ = std::string(stageMsg);
                auto s = captureSnapshotLocked();
                if (s) {
                    progressSnap = std::move(*s);
                }
            }
            if (progressSnap) {
                notifySnapshotUpdated(*progressSnap);
            }
        });
    guard.releaseNow();

    if (appCancelToken_.isCancelled() ||
        (!batchRes && batchRes.error().code == ErrorCode::Cancelled)) {
        std::optional<DomainSnapshot> cancelSnap;
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            replenishStage_.reset();
            auto s = captureSnapshotLocked();
            if (s) {
                cancelSnap = std::move(*s);
            }
        }
        if (cancelSnap) {
            notifySnapshotUpdated(*cancelSnap);
        }
        return;
    }

    std::optional<DomainSnapshot> finishSnap;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        replenishStage_.reset();
        if (batchRes) {
            lastSyncError_.reset();
        } else {
            lastSyncError_ = batchRes.error().message;
            if (logger_ != nullptr) {
                logger_->log(pal::LogLevel::Warn,
                             "DailyCardService",
                             "Replenish batch failed: " + batchRes.error().message);
            }
        }
        auto s = captureSnapshotLocked();
        if (s) {
            finishSnap = std::move(*s);
        }
    }

    if (finishSnap) {
        notifySnapshotUpdated(*finishSnap);
    }

    // Only continue topping up automatically when the previous batch succeeded and buffer is still < 9.
    if (batchRes && !appCancelToken_.isCancelled()) {
        maybeTriggerReplenish(false);
    }
}

// --- SettingsService ---

SettingsService::SettingsService(std::shared_ptr<ports::IConfigRepository> configRepo,
                                 std::shared_ptr<ports::ILlmClient> llmClient,
                                 std::shared_ptr<DailyCardService> dailyCardService)
    : configRepo_(std::move(configRepo)),
      llmClient_(std::move(llmClient)),
      dailyCardService_(std::move(dailyCardService)) {}

Result<AppSettings> SettingsService::getSettings() const {
    return configRepo_->loadSettings();
}

Result<AppSettings> SettingsService::saveSettings(const AppSettings& rawSettings) {
    AppSettings clean;
    clean.llm.baseUrl = CardTextPolicy::trimAsciiWhitespace(rawSettings.llm.baseUrl);
    clean.llm.apiKey = CardTextPolicy::trimAsciiWhitespace(rawSettings.llm.apiKey);
    clean.llm.model = CardTextPolicy::trimAsciiWhitespace(rawSettings.llm.model);
    clean.search.searxngBaseUrl =
        CardTextPolicy::trimAsciiWhitespace(rawSettings.search.searxngBaseUrl);
    clean.dailyResetTime = CardTextPolicy::trimAsciiWhitespace(rawSettings.dailyResetTime);
    clean.theme = rawSettings.theme;

    if (clean.llm.baseUrl.empty()) {
        clean.llm.baseUrl = "https://api.anthropic.com";
    }
    if (!isValidHttpsUrl(clean.llm.baseUrl)) {
        return fail(ErrorCode::InvalidArgument,
                    "SettingsService",
                    "LLM Base URL must use https:// to protect API credentials");
    }
    if (clean.llm.model.empty()) {
        clean.llm.model = "claude-sonnet-4-6";
    }
    if (!clean.search.searxngBaseUrl.empty() &&
        !isValidHttpOrHttpsUrl(clean.search.searxngBaseUrl)) {
        return fail(ErrorCode::InvalidArgument,
                    "SettingsService",
                    "SearXNG Base URL must start with http:// or https://");
    }

    auto resetTimeCheck = CycleCalculator::parseResetTime(clean.dailyResetTime);
    if (!resetTimeCheck) {
        return Unexpected(resetTimeCheck.error());
    }

    auto saveRes = configRepo_->saveSettings(clean);
    if (!saveRes) {
        return Unexpected(saveRes.error());
    }

    if (dailyCardService_ != nullptr) {
        auto syncRes = dailyCardService_->onSettingsUpdated(clean);
        if (!syncRes) {
            return Unexpected(syncRes.error());
        }
    }
    return clean;
}

Result<ConnectionTestReport> SettingsService::testConnection(const LlmConfig& rawConfig,
                                                             const CancelToken& cancelToken) {
    LlmConfig clean;
    clean.baseUrl = CardTextPolicy::trimAsciiWhitespace(rawConfig.baseUrl);
    clean.apiKey = CardTextPolicy::trimAsciiWhitespace(rawConfig.apiKey);
    clean.model = CardTextPolicy::trimAsciiWhitespace(rawConfig.model);

    if (!isValidHttpsUrl(clean.baseUrl)) {
        return fail(ErrorCode::InvalidArgument,
                    "SettingsService",
                    "LLM Base URL must use https:// to protect API credentials");
    }
    if (clean.apiKey.empty()) {
        return fail(ErrorCode::InvalidArgument,
                    "SettingsService",
                    "API Key must not be empty");
    }
    if (clean.model.empty()) {
        clean.model = "claude-sonnet-4-6";
    }

    return llmClient_->testConnection(clean, cancelToken);
}

// --- PromptService ---

namespace {

struct CleanTemplateInput {
    std::string name;
    std::string content;
};

Result<CleanTemplateInput> validateTemplateInput(const std::string& rawName,
                                                 const std::string& rawContent) {
    const auto trimmedName = CardTextPolicy::trimAsciiWhitespace(rawName);
    const auto trimmedContent = CardTextPolicy::trimAsciiWhitespace(rawContent);

    const auto nameCp = CardTextPolicy::countUtf8CodePoints(trimmedName);
    const auto contentCp = CardTextPolicy::countUtf8CodePoints(trimmedContent);
    if (!nameCp.has_value() || !contentCp.has_value()) {
        return fail(ErrorCode::InvalidArgument,
                    "PromptService",
                    "Prompt 模板名称或正文包含非法 UTF-8 字符");
    }
    if (*nameCp == 0U || *nameCp > PromptService::kMaxPromptNameCodePoints) {
        return fail(ErrorCode::InvalidArgument,
                    "PromptService",
                    "模板名称长度需在 1～40 个字符之间");
    }
    if (*contentCp < PromptService::kMinPromptCodePoints ||
        *contentCp > PromptService::kMaxPromptCodePoints) {
        return fail(ErrorCode::InvalidArgument,
                    "PromptService",
                    "Prompt 模板内容长度需在 50～8000 个字符之间");
    }
    return CleanTemplateInput{trimmedName, trimmedContent};
}

} // namespace

PromptService::PromptService(std::shared_ptr<ports::IPromptStore> promptStore,
                             std::shared_ptr<DailyCardService> dailyCardService)
    : promptStore_(std::move(promptStore)),
      dailyCardService_(std::move(dailyCardService)) {}

Result<PromptCatalog> PromptService::getCatalog() const {
    return promptStore_->loadCatalog();
}

Result<PromptCatalog> PromptService::selectTemplate(const std::string& id) {
    const auto trimmedId = CardTextPolicy::trimAsciiWhitespace(id);
    if (trimmedId.empty()) {
        return fail(ErrorCode::InvalidArgument, "PromptService", "模板 ID 不能为空");
    }
    auto res = promptStore_->selectActiveTemplate(trimmedId);
    if (res && dailyCardService_ != nullptr) {
        dailyCardService_->checkLowWatermark();
    }
    return res;
}

Result<PromptCatalog> PromptService::createTemplate(const std::string& name,
                                                    const std::string& content,
                                                    bool setActive) {
    auto validRes = validateTemplateInput(name, content);
    if (!validRes) {
        return Unexpected(validRes.error());
    }
    auto res =
        promptStore_->createCustomTemplate(validRes->name, validRes->content, setActive);
    if (res && setActive && dailyCardService_ != nullptr) {
        dailyCardService_->checkLowWatermark();
    }
    return res;
}

Result<PromptCatalog> PromptService::updateTemplate(const std::string& id,
                                                    const std::string& name,
                                                    const std::string& content) {
    const auto trimmedId = CardTextPolicy::trimAsciiWhitespace(id);
    if (trimmedId.empty()) {
        return fail(ErrorCode::InvalidArgument, "PromptService", "模板 ID 不能为空");
    }
    auto validRes = validateTemplateInput(name, content);
    if (!validRes) {
        return Unexpected(validRes.error());
    }
    auto res =
        promptStore_->updateCustomTemplate(trimmedId, validRes->name, validRes->content);
    if (res && dailyCardService_ != nullptr) {
        dailyCardService_->checkLowWatermark();
    }
    return res;
}

Result<PromptCatalog> PromptService::deleteTemplate(const std::string& id) {
    const auto trimmedId = CardTextPolicy::trimAsciiWhitespace(id);
    if (trimmedId.empty()) {
        return fail(ErrorCode::InvalidArgument, "PromptService", "模板 ID 不能为空");
    }
    auto res = promptStore_->deleteCustomTemplate(trimmedId);
    if (res && dailyCardService_ != nullptr) {
        dailyCardService_->checkLowWatermark();
    }
    return res;
}

// --- HistoryService ---

HistoryService::HistoryService(std::shared_ptr<ports::ICardRepository> cardRepo,
                               std::shared_ptr<DailyCardService> dailyCardService)
    : cardRepo_(std::move(cardRepo)),
      dailyCardService_(std::move(dailyCardService)) {}

Result<std::vector<HistoryItem>> HistoryService::listHistory(const HistoryFilter& filter) const {
    HistoryFilter bounded = filter;
    if (bounded.limit == 0U || bounded.limit > 1000U) {
        bounded.limit = 200U;
    }
    return cardRepo_->queryHistory(bounded);
}

Result<DomainSnapshot> HistoryService::restoreCard(const std::string& cardId) {
    const auto trimmed = CardTextPolicy::trimAsciiWhitespace(cardId);
    if (trimmed.empty()) {
        return fail(ErrorCode::InvalidArgument,
                    "HistoryService",
                    "cardId must not be empty");
    }
    auto restoreRes = cardRepo_->restoreCardToFront(trimmed);
    if (!restoreRes) {
        return Unexpected(restoreRes.error());
    }
    return dailyCardService_->onHistoryCardRestored();
}

} // namespace dailycard::domain
