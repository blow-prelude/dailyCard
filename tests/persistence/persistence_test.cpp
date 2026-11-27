#include "infra/local_secret_obfuscator.hpp"
#include "infra/system_clock.hpp"
#include "persistence/asset_stores.hpp"
#include "persistence/database_manager.hpp"
#include "persistence/sqlite_repositories.hpp"

#include <filesystem>
#include <gtest/gtest.h>

namespace dailycard::persistence::testing {

TEST(PersistenceTest, LoadsRealSeedCardsAndEnforcesAtomicFrontConsumptionWithCheckIn) {
    const std::filesystem::path resourceDir(DAILYCARD_SOURCE_RESOURCE_DIR);
    JsonSeedCardLoader seedLoader(resourceDir / "seed_cards.json");

    auto seedRes = seedLoader.loadSeedGroups();
    ASSERT_TRUE(seedRes.has_value()) << seedRes.error().message;
    ASSERT_EQ(seedRes->size(), 3U);

    auto clock = std::make_shared<infra::SystemClock>();
    auto db = std::make_shared<DatabaseManager>(":memory:");
    ASSERT_TRUE(db->initialize("2026-11-27T00:00:00Z").has_value());

    SqliteCardRepository cardRepo(db, clock);
    SqliteCheckInRepository checkInRepo(db, clock);

    ASSERT_TRUE(cardRepo.appendCardGroups(*seedRes).has_value());
    EXPECT_EQ(*cardRepo.countBufferedCards(), 9U);

    auto front = cardRepo.peekFrontCard();
    ASSERT_TRUE(front.has_value() && front->has_value());
    EXPECT_EQ((*front)->id, "seed-g1-1");

    // Attempting to consume the 2nd card ("seed-g1-2") MUST fail and leave DB unchanged!
    ports::ConsumeFrontSpec wrongFront;
    wrongFront.expectedCardId = "seed-g1-2";
    wrongFront.reason = domain::ConsumeReason::CheckedIn;
    wrongFront.cycleId = "2026-11-27";
    wrongFront.consumedAtIso = "2026-11-27T06:00:00Z";
    wrongFront.recordCycleCheckIn = true;

    auto wrongRes = cardRepo.consumeFrontCardAtomic(wrongFront);
    ASSERT_FALSE(wrongRes.has_value());
    EXPECT_EQ(wrongRes.error().code, ErrorCode::InvalidArgument);
    EXPECT_EQ(*cardRepo.countBufferedCards(), 9U);
    EXPECT_FALSE(*checkInRepo.isCycleCheckedIn("2026-11-27"));

    // Consuming actual front card ("seed-g1-1") with check-in commits both atomically!
    ports::ConsumeFrontSpec validFront = wrongFront;
    validFront.expectedCardId = "seed-g1-1";
    ASSERT_TRUE(cardRepo.consumeFrontCardAtomic(validFront).has_value());
    EXPECT_EQ(*cardRepo.countBufferedCards(), 8U);
    EXPECT_EQ(*cardRepo.countConsumedCards(), 1U);
    EXPECT_TRUE(*checkInRepo.isCycleCheckedIn("2026-11-27"));
    EXPECT_EQ(*checkInRepo.countTotalCheckedCycles(), 1);
    EXPECT_EQ(*checkInRepo.getLatestCheckedCycleId(), std::optional<std::string>("2026-11-27"));

    // Query history and restore to front
    domain::HistoryFilter filter;
    filter.domain = "c++";
    auto hist = cardRepo.queryHistory(filter);
    ASSERT_TRUE(hist.has_value());
    ASSERT_EQ(hist->size(), 1U);
    EXPECT_EQ((*hist)[0].card.id, "seed-g1-1");

    ASSERT_TRUE(cardRepo.restoreCardToFront("seed-g1-1").has_value());
    EXPECT_EQ(*cardRepo.countBufferedCards(), 9U);
    auto restoredFront = cardRepo.peekFrontCard();
    ASSERT_TRUE(restoredFront.has_value() && restoredFront->has_value());
    EXPECT_EQ((*restoredFront)->id, "seed-g1-1");

    // Verify CHECK constraint rolls back whole batch if charCount > 200
    domain::CardGroup badGroup = (*seedRes)[0];
    badGroup.groupId = "bad-group";
    for (auto& c : badGroup.cards) {
        c.id += "-bad";
        c.groupId = "bad-group";
        c.charCount = 250; // violates CHECK(char_count BETWEEN 50 AND 200)
    }
    auto badAppend = cardRepo.appendCardGroups({badGroup});
    ASSERT_FALSE(badAppend.has_value());
    EXPECT_EQ(badAppend.error().code, ErrorCode::StorageIoError);
    EXPECT_EQ(*cardRepo.countBufferedCards(), 9U);
}

TEST(PersistenceTest, SeparatesDomainSettingsFromShellPixelPreferencesAndManagesPrompts) {
    auto clock = std::make_shared<infra::SystemClock>();
    auto obf = std::make_shared<infra::LocalSecretObfuscator>("test-persist-salt");
    auto db = std::make_shared<DatabaseManager>(":memory:");
    ASSERT_TRUE(db->initialize().has_value());

    SqliteConfigRepository cfgRepo(db, obf, clock);
    SqliteShellPreferencesStore prefStore(db, clock);

    domain::AppSettings cfg;
    cfg.llm.baseUrl = "https://gateway.example.com";
    cfg.llm.apiKey = "sk-ant-secret-key-999";
    cfg.llm.model = "claude-sonnet-4-6";
    cfg.search.searxngBaseUrl = "https://searx.example.com";
    cfg.dailyResetTime = "14:15";
    cfg.theme = domain::ThemeMode::Dark;

    ASSERT_TRUE(cfgRepo.saveSettings(cfg).has_value());

    ports::ShellPreferences prefs;
    prefs.pillOffsetRight = 64;
    prefs.pillOffsetTop = 96;
    prefs.minimizedToTray = true;
    ASSERT_TRUE(prefStore.savePreferences(prefs).has_value());

    auto loadedCfg = cfgRepo.loadSettings();
    ASSERT_TRUE(loadedCfg.has_value());
    EXPECT_EQ(loadedCfg->llm.baseUrl, "https://gateway.example.com");
    EXPECT_EQ(loadedCfg->llm.apiKey, "sk-ant-secret-key-999");
    EXPECT_EQ(loadedCfg->dailyResetTime, "14:15");
    EXPECT_EQ(loadedCfg->theme, domain::ThemeMode::Dark);

    auto loadedPrefs = prefStore.loadPreferences();
    ASSERT_TRUE(loadedPrefs.has_value());
    EXPECT_EQ(loadedPrefs->pillOffsetRight, 64);
    EXPECT_EQ(loadedPrefs->pillOffsetTop, 96);
    EXPECT_TRUE(loadedPrefs->minimizedToTray);

    // Prompt store override and reset
    const std::filesystem::path resourceDir(DAILYCARD_SOURCE_RESOURCE_DIR);
    const auto tmpDir =
        std::filesystem::temp_directory_path() / "dailycard_prompt_store_test";
    std::filesystem::remove_all(tmpDir);

    FilePromptTemplateStore promptStore(
        resourceDir / "prompts" / "default_curator.md",
        tmpDir / "custom_curator.md");

    auto defDoc = promptStore.loadPrompt();
    ASSERT_TRUE(defDoc.has_value());
    EXPECT_FALSE(defDoc->isCustom);
    EXPECT_FALSE(defDoc->content.empty());

    auto savedDoc = promptStore.saveCustomPrompt("自定义系统提示词内容，专门考察 Linux 内存管理与页表隔离。");
    ASSERT_TRUE(savedDoc.has_value());
    EXPECT_TRUE(savedDoc->isCustom);

    auto resetDoc = promptStore.resetToDefault();
    ASSERT_TRUE(resetDoc.has_value());
    EXPECT_FALSE(resetDoc->isCustom);
    EXPECT_EQ(resetDoc->content, defDoc->content);

    std::filesystem::remove_all(tmpDir);
}

} // namespace dailycard::persistence::testing
