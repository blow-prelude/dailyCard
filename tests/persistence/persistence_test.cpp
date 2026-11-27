#include "infra/local_secret_obfuscator.hpp"
#include "infra/system_clock.hpp"
#include "persistence/asset_stores.hpp"
#include "persistence/database_manager.hpp"
#include "persistence/sqlite_repositories.hpp"

#include <filesystem>
#include <fstream>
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

    // Multi-template prompt catalog: built-ins, custom CRUD, active fallback, and legacy migration
    const std::filesystem::path resourceDir(DAILYCARD_SOURCE_RESOURCE_DIR);
    const auto tmpDir =
        std::filesystem::temp_directory_path() / "dailycard_prompt_store_test";
    std::filesystem::remove_all(tmpDir);

    FilePromptTemplateStore promptStore(resourceDir / "prompts", tmpDir);

    auto initCat = promptStore.loadCatalog();
    ASSERT_TRUE(initCat.has_value()) << initCat.error().message;
    ASSERT_EQ(initCat->templates.size(), 2U);
    EXPECT_EQ(initCat->activeId, FilePromptTemplateStore::kBuiltinPracticalId);
    EXPECT_EQ(initCat->templates[0].id, FilePromptTemplateStore::kBuiltinPracticalId);
    EXPECT_TRUE(initCat->templates[0].isBuiltin);
    EXPECT_EQ(initCat->templates[1].id, FilePromptTemplateStore::kBuiltinDeepId);
    EXPECT_TRUE(initCat->templates[1].isBuiltin);

    auto activePractical = promptStore.loadActivePrompt();
    ASSERT_TRUE(activePractical.has_value());
    EXPECT_EQ(activePractical->id, FilePromptTemplateStore::kBuiltinPracticalId);

    // Switch active template to deep-dive built-in
    auto switchedDeep =
        promptStore.selectActiveTemplate(FilePromptTemplateStore::kBuiltinDeepId);
    ASSERT_TRUE(switchedDeep.has_value());
    EXPECT_EQ(switchedDeep->activeId, FilePromptTemplateStore::kBuiltinDeepId);
    EXPECT_EQ(promptStore.loadActivePrompt()->id, FilePromptTemplateStore::kBuiltinDeepId);

    // Built-in templates MUST reject direct overwrite or deletion
    EXPECT_EQ(promptStore
                  .updateCustomTemplate(
                      FilePromptTemplateStore::kBuiltinPracticalId, "篡改内置", "内容")
                  .error()
                  .code,
              ErrorCode::InvalidArgument);
    EXPECT_EQ(
        promptStore.deleteCustomTemplate(FilePromptTemplateStore::kBuiltinDeepId).error().code,
        ErrorCode::InvalidArgument);

    // Create custom template and activate it
    auto afterCreate = promptStore.createCustomTemplate(
        "Linux 网络排障专项",
        "你是一位资深网络研发工程师，专门剖析 TCP 状态机、全连接队列、epoll 与抓包排障细节。",
        true);
    ASSERT_TRUE(afterCreate.has_value());
    ASSERT_EQ(afterCreate->templates.size(), 3U);
    const std::string customId = afterCreate->templates[2].id;
    EXPECT_FALSE(afterCreate->templates[2].isBuiltin);
    EXPECT_EQ(afterCreate->activeId, customId);

    // Update custom template and verify persistence across store re-instantiation
    auto afterUpdate = promptStore.updateCustomTemplate(
        customId,
        "Linux 网络与 IO 专项",
        "更新后的自定义系统提示词内容，专门考察 Linux 网络套接字状态与 IO 多路复用实战。");
    ASSERT_TRUE(afterUpdate.has_value());

    FilePromptTemplateStore reloadedStore(resourceDir / "prompts", tmpDir);
    auto reloadedActive = reloadedStore.loadActivePrompt();
    ASSERT_TRUE(reloadedActive.has_value());
    EXPECT_EQ(reloadedActive->id, customId);
    EXPECT_EQ(reloadedActive->name, "Linux 网络与 IO 专项");

    // Deleting the active custom template MUST fall back to default practical built-in
    auto afterDelete = reloadedStore.deleteCustomTemplate(customId);
    ASSERT_TRUE(afterDelete.has_value());
    EXPECT_EQ(afterDelete->templates.size(), 2U);
    EXPECT_EQ(afterDelete->activeId, FilePromptTemplateStore::kBuiltinPracticalId);

    // Verify seamless migration from legacy single-file custom_curator.md
    const auto legacyDir = tmpDir / "legacy_cfg";
    std::filesystem::create_directories(legacyDir);
    {
        std::ofstream out(legacyDir / "custom_curator.md", std::ios::binary);
        out << "旧版遗留的自定义系统提示词内容，在升级多模板后应当自动迁移并保持激活状态。\n";
    }
    FilePromptTemplateStore migratedStore(resourceDir / "prompts", legacyDir);
    auto migratedCat = migratedStore.loadCatalog();
    ASSERT_TRUE(migratedCat.has_value());
    ASSERT_EQ(migratedCat->templates.size(), 3U);
    EXPECT_EQ(migratedCat->activeId, "custom-legacy");
    EXPECT_FALSE(migratedCat->templates[2].isBuiltin);

    std::filesystem::remove_all(tmpDir);
}

} // namespace dailycard::persistence::testing
