#include "platform/linux_x11/flock_single_instance.hpp"
#include "platform/linux_x11/xdg_platform_paths.hpp"

#include <cstdlib>
#include <filesystem>
#include <glib.h>
#include <gtest/gtest.h>

namespace dailycard::platform::linux_x11::testing {

TEST(XdgPlatformPathsTest, ResolvesEnvironmentOverridesAndCreatesDirectories) {
    const auto base =
        std::filesystem::temp_directory_path() / "dailycard_xdg_paths_test";
    std::filesystem::remove_all(base);

    ::setenv("XDG_CONFIG_HOME", (base / "cfg").c_str(), 1);
    ::setenv("XDG_DATA_HOME", (base / "data").c_str(), 1);
    ::setenv("XDG_CACHE_HOME", (base / "cache").c_str(), 1);

    XdgPlatformPaths paths;
    EXPECT_EQ(paths.configDir(), base / "cfg" / "dailyCard");
    EXPECT_EQ(paths.dataDir(), base / "data" / "dailyCard");
    EXPECT_EQ(paths.cacheDir(), base / "cache" / "dailyCard");

    ASSERT_TRUE(paths.ensureDirectoriesExist().has_value());
    EXPECT_TRUE(std::filesystem::is_directory(paths.configDir()));
    EXPECT_TRUE(std::filesystem::is_directory(paths.dataDir()));
    EXPECT_TRUE(std::filesystem::is_directory(paths.cacheDir()));

    EXPECT_TRUE(std::filesystem::exists(paths.resourceDir() / "seed_cards.json"));

    ::unsetenv("XDG_CONFIG_HOME");
    ::unsetenv("XDG_DATA_HOME");
    ::unsetenv("XDG_CACHE_HOME");
    std::filesystem::remove_all(base);
}

TEST(FlockSingleInstanceGuardTest, AcquiresExclusiveLockAndNotifiesPrimaryOnSecondaryLaunch) {
    const auto rtDir =
        std::filesystem::temp_directory_path() / "dailycard_flock_guard_test";
    std::filesystem::remove_all(rtDir);

    int activateCount = 0;
    {
        FlockSingleInstanceGuard primary(rtDir, "test_inst");
        primary.setSecondaryLaunchCallback([&activateCount]() { ++activateCount; });

        auto r1 = primary.tryAcquirePrimaryInstance();
        ASSERT_TRUE(r1.has_value());
        EXPECT_TRUE(*r1);

        // Secondary instance must detect lock and send ACTIVATE over Unix socket
        FlockSingleInstanceGuard secondary(rtDir, "test_inst");
        auto r2 = secondary.tryAcquirePrimaryInstance();
        ASSERT_TRUE(r2.has_value());
        EXPECT_FALSE(*r2);

        // Pump default GLib main context to dispatch the socket watch callback
        while (g_main_context_pending(nullptr)) {
            g_main_context_iteration(nullptr, FALSE);
        }
        EXPECT_EQ(activateCount, 1);
    }

    // After primary guard is destroyed, a new instance can acquire the lock again
    FlockSingleInstanceGuard nextPrimary(rtDir, "test_inst");
    auto r3 = nextPrimary.tryAcquirePrimaryInstance();
    ASSERT_TRUE(r3.has_value());
    EXPECT_TRUE(*r3);

    std::filesystem::remove_all(rtDir);
}

} // namespace dailycard::platform::linux_x11::testing
