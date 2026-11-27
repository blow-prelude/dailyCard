#pragma once

#include "dailycard/common/i_clock.hpp"
#include "dailycard/pal/i_system_env.hpp"
#include "dailycard/ports/i_repositories.hpp"
#include "dailycard/ports/i_shell_preferences_store.hpp"
#include "persistence/database_manager.hpp"
#include <memory>

namespace dailycard::persistence {

class SqliteCardRepository final : public ports::ICardRepository {
public:
    SqliteCardRepository(std::shared_ptr<DatabaseManager> dbManager,
                         std::shared_ptr<IClock> clock);
    ~SqliteCardRepository() override = default;

    Result<std::optional<domain::Card>> peekFrontCard() override;
    VoidResult consumeFrontCardAtomic(const ports::ConsumeFrontSpec& spec) override;
    VoidResult restoreCardToFront(const std::string& cardId) override;
    Result<std::size_t> countBufferedCards() override;
    Result<std::size_t> countConsumedCards() override;
    VoidResult appendCardGroups(const std::vector<domain::CardGroup>& groups) override;
    Result<std::vector<domain::HistoryItem>> queryHistory(
        const domain::HistoryFilter& filter) override;
    Result<std::vector<domain::TopicFingerprint>> listAllTopicFingerprints() override;

private:
    std::shared_ptr<DatabaseManager> dbManager_;
    std::shared_ptr<IClock> clock_;
};

class SqliteCheckInRepository final : public ports::ICheckInRepository {
public:
    SqliteCheckInRepository(std::shared_ptr<DatabaseManager> dbManager,
                            std::shared_ptr<IClock> clock);
    ~SqliteCheckInRepository() override = default;

    Result<bool> isCycleCheckedIn(const std::string& cycleId) override;
    VoidResult markCycleCheckedIn(const std::string& cycleId,
                                  const std::string& checkedAtIso) override;
    Result<int> countTotalCheckedCycles() override;
    Result<std::optional<std::string>> getLatestCheckedCycleId() override;
    Result<std::optional<std::string>> getLastObservedCycleId() override;
    VoidResult setLastObservedCycleId(const std::string& cycleId) override;

private:
    std::shared_ptr<DatabaseManager> dbManager_;
    std::shared_ptr<IClock> clock_;
};

class SqliteConfigRepository final : public ports::IConfigRepository {
public:
    SqliteConfigRepository(std::shared_ptr<DatabaseManager> dbManager,
                           std::shared_ptr<pal::ISecretObfuscator> secretObfuscator,
                           std::shared_ptr<IClock> clock);
    ~SqliteConfigRepository() override = default;

    Result<domain::AppSettings> loadSettings() override;
    VoidResult saveSettings(const domain::AppSettings& settings) override;

private:
    std::shared_ptr<DatabaseManager> dbManager_;
    std::shared_ptr<pal::ISecretObfuscator> secretObfuscator_;
    std::shared_ptr<IClock> clock_;
};

class SqliteShellPreferencesStore final : public ports::IShellPreferencesStore {
public:
    SqliteShellPreferencesStore(std::shared_ptr<DatabaseManager> dbManager,
                                std::shared_ptr<IClock> clock);
    ~SqliteShellPreferencesStore() override = default;

    Result<ports::ShellPreferences> loadPreferences() override;
    VoidResult savePreferences(const ports::ShellPreferences& prefs) override;

private:
    std::shared_ptr<DatabaseManager> dbManager_;
    std::shared_ptr<IClock> clock_;
};

} // namespace dailycard::persistence
