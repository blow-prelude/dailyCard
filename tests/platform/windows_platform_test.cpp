#include "platform/win32/desktop.hpp"
#include "platform/win32/web_client.hpp"
#include "infra/spdlog_logger.hpp"
#include "persistence/asset_stores.hpp"
#include "persistence/database_manager.hpp"

#include <gtest/gtest.h>
#include <fstream>

namespace dailycard::platform::win32 {
namespace fs = std::filesystem;

TEST(WindowsWebClient, RejectsPrivateRequestsAndHonorsCancellationBeforeNetworkAccess) {
    WebClient client;
    pal::HttpRequest req;
    req.url = "file:///local";
    EXPECT_EQ(client.execute(req, {}).error().code, ErrorCode::InvalidArgument);
    req.url = "https://example.invalid/";
    req.method = "POST";
    EXPECT_EQ(client.execute(req, {}).error().code, ErrorCode::InvalidArgument);
    req.method = "GET";
    req.headers["x-api-key"] = "fixture";
    EXPECT_EQ(client.execute(req, {}).error().code, ErrorCode::InvalidArgument);
    req.headers.clear();
    CancelSource cancel;
    cancel.cancel();
    EXPECT_EQ(client.execute(req, cancel.token()).error().code, ErrorCode::Cancelled);
}

TEST(WindowsWorkspace, StoresDatabasePromptsLogsAndBrowserProfileUnderUnicodeWorkspace) {
    const auto root = fs::path(TEST_WORKSPACE) / L"中文 工作区";
    fs::create_directories(root);
    WorkspacePaths paths(root);
    ASSERT_TRUE(paths.ensureDirectoriesExist());
    ASSERT_TRUE(paths.ensureDirectoriesExist());

    const auto local = root / ".dailycard";
    EXPECT_EQ(paths.dataDir(), local / "data");
    EXPECT_EQ(paths.configDir(), local / "config");
    EXPECT_EQ(paths.cacheDir(), local / "cache");
    EXPECT_TRUE(fs::is_directory(local / "cache/tmp"));
    EXPECT_EQ(paths.webViewProfileDir(), local / "cache/webview2");
    EXPECT_TRUE(fs::is_directory(local / "cache/webview2"));

    persistence::DatabaseManager db(paths);
    ASSERT_TRUE(db.initialize());
    EXPECT_TRUE(fs::is_regular_file(local / "data/dailycard.db"));
    infra::SpdlogLogger logger(paths, false);
    logger.log(pal::LogLevel::Info, "Fixture", "中文日志");
    EXPECT_TRUE(fs::is_regular_file(local / "cache/logs/dailycard.log"));

    WorkspacePaths source;
    persistence::FilePromptTemplateStore prompts(source.resourceDir() / "prompts", paths.configDir());
    ASSERT_TRUE(prompts.selectActiveTemplate(persistence::FilePromptTemplateStore::kBuiltinDeepId));
    EXPECT_TRUE(fs::is_regular_file(local / "config/prompt_templates.json"));
}

TEST(WindowsWorkspace, RejectsCDriveRelativeAndUnavailableRootsWithoutFallback) {
    EXPECT_FALSE(WorkspacePaths(L"C:\\").ensureDirectoriesExist());
    EXPECT_FALSE(WorkspacePaths(L".").ensureDirectoriesExist());
    const auto root = fs::path(TEST_WORKSPACE) / "blocked";
    fs::create_directories(root);
    std::ofstream(root / ".dailycard") << "not a directory";
    EXPECT_FALSE(WorkspacePaths(root).ensureDirectoriesExist());
}

TEST(WindowsWorkspace, SetsTemporaryAndWebViewPathsForThisProcessOnly) {
    const auto root = fs::path(TEST_WORKSPACE) / "environment";
    fs::create_directories(root);
    const auto cwd = fs::current_path();
    WorkspacePaths paths(root);
    ASSERT_TRUE(paths.ensureDirectoriesExist());
    ASSERT_TRUE(paths.configureProcess());
    EXPECT_TRUE(fs::equivalent(fs::temp_directory_path(), paths.cacheDir() / "tmp"));
    EXPECT_EQ(fs::current_path(), root);
    fs::current_path(cwd);
}

TEST(WindowsSecrets, EncryptsAndRestoresForCurrentUser) {
    WindowsSecrets secrets;
    const std::string key = "fixture-only-test-key";
    const auto encrypted = secrets.protect(key);
    ASSERT_TRUE(encrypted);
    EXPECT_EQ(encrypted->find(key), std::string::npos);
    const auto restored = secrets.unprotect(*encrypted);
    ASSERT_TRUE(restored);
    EXPECT_EQ(*restored, key);
    EXPECT_FALSE(secrets.unprotect("dpapi:invalid"));
    EXPECT_TRUE(secrets.protect("")->empty());
    EXPECT_TRUE(secrets.unprotect("")->empty());
}

} // namespace dailycard::platform::win32
