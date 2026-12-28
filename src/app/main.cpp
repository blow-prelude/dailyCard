#include "dailycard/common/cancel_token.hpp"
#include "domain/curator_pipeline.hpp"
#include "domain/daily_card_service.hpp"
#include "gateway/anthropic_llm_client.hpp"
#include "gateway/composite_web_search_engine.hpp"
#include "gateway/lexbor_content_extractor.hpp"
#include "infra/cpr_http_client.hpp"
#include "infra/spdlog_logger.hpp"
#include "infra/system_clock.hpp"
#include "infra/thread_pool_scheduler.hpp"
#include "persistence/asset_stores.hpp"
#include "persistence/database_manager.hpp"
#include "persistence/sqlite_repositories.hpp"
#if defined(_WIN32)
#include "platform/win32/desktop.hpp"
#include "platform/win32/web_client.hpp"
#else
#include "infra/local_secret_obfuscator.hpp"
#include "platform/linux_x11/ayatana_system_tray.hpp"
#include "platform/linux_x11/flock_single_instance.hpp"
#include "platform/linux_x11/gdk_screen_metrics.hpp"
#include "platform/linux_x11/gtk_application_loop.hpp"
#include "platform/linux_x11/gtk_x11_window_surface.hpp"
#include "platform/linux_x11/xdg_platform_paths.hpp"
#endif
#include "presentation/shell_coordinator.hpp"

#include <cstring>
#include <iostream>
#include <memory>

namespace {
int startupFailure(const dailycard::Error& error) {
#if defined(_WIN32)
    dailycard::platform::win32::reportStartupError(error.message);
#else
    std::cerr << "[DailyCard] " << error.message << '\n';
#endif
    return 1;
}
} // namespace

int main(int argc, char** argv) {
    using namespace dailycard;

    bool openCardOnLaunch = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--open-card") == 0) {
            openCardOnLaunch = true;
        }
    }

#if defined(_WIN32)
    auto paths = std::make_shared<platform::win32::WorkspacePaths>();
    auto appLoop = std::make_shared<platform::win32::ApplicationLoop>();
    pal::ISingleInstanceGuard& instanceGuard = *appLoop;
    auto secretObfuscator = std::make_shared<platform::win32::WindowsSecrets>();
#else
    auto paths = std::make_shared<platform::linux_x11::XdgPlatformPaths>();
    auto appLoop = std::make_shared<platform::linux_x11::GtkApplicationLoop>();
    platform::linux_x11::FlockSingleInstanceGuard instanceGuard("dailycard");
    auto secretObfuscator = std::make_shared<infra::LocalSecretObfuscator>();
#endif
    if (auto result = paths->ensureDirectoriesExist(); !result) return startupFailure(result.error());
#if defined(_WIN32)
    if (auto result = paths->configureProcess(); !result) return startupFailure(result.error());
#endif
    if (auto result = appLoop->initialize(argc, argv); !result) return startupFailure(result.error());

    auto acquireRes = instanceGuard.tryAcquirePrimaryInstance();
    if (!acquireRes) return startupFailure(acquireRes.error());
    if (!*acquireRes) {
        // Another instance is already active and has been sent the ACTIVATE signal.
        return 0;
    }

    CancelSource appCancelSource;
    const CancelToken appCancelToken = appCancelSource.token();
    appLoop->setShutdownSignalHandler([&appCancelSource]() { appCancelSource.cancel(); });

    // L6 Common Infrastructure
    auto logger = std::make_shared<infra::SpdlogLogger>(*paths, true);
    auto clock = std::make_shared<infra::SystemClock>();
    auto modelHttp = std::make_shared<infra::CprHttpClient>();
#if defined(_WIN32)
    auto webHttp = std::make_shared<platform::win32::WebClient>();
#else
    auto webHttp = modelHttp;
#endif
    auto scheduler = std::make_shared<infra::ThreadPoolScheduler>(2);

    logger->log(pal::LogLevel::Info,
                "Main",
                "Starting DailyCard desktop host (log=" +
                    (paths->cacheDir() / "logs" / "dailycard.log").u8string() +
                    ", db=" + (paths->dataDir() / "dailycard.db").u8string() + ")");

    // L4 Persistence
    auto dbManager = std::make_shared<persistence::DatabaseManager>(*paths);
    if (auto dbRes = dbManager->initialize(clock->utcNowIso8601()); !dbRes) {
        logger->log(pal::LogLevel::Error, "Main", dbRes.error().message);
        scheduler->shutdown();
        return startupFailure(dbRes.error());
    }

    auto cardRepo = std::make_shared<persistence::SqliteCardRepository>(dbManager, clock);
    auto checkInRepo = std::make_shared<persistence::SqliteCheckInRepository>(dbManager, clock);
    auto configRepo = std::make_shared<persistence::SqliteConfigRepository>(
        dbManager, secretObfuscator, clock);
    auto shellPrefsStore =
        std::make_shared<persistence::SqliteShellPreferencesStore>(dbManager, clock);
    auto seedLoader = std::make_shared<persistence::JsonSeedCardLoader>(paths);
    auto promptStore = std::make_shared<persistence::FilePromptTemplateStore>(paths);

    // L5 External Knowledge & Model Gateways
    auto searchEngine =
        std::make_shared<gateway::CompositeWebSearchEngine>(webHttp, logger);
    auto contentExtractor =
        std::make_shared<gateway::LexborContentExtractor>(webHttp, logger);
    auto llmClient = std::make_shared<gateway::AnthropicLlmClient>(modelHttp, logger);

    // L3 Core Business Domain
    auto curatorPipeline = std::make_shared<domain::CuratorPipeline>(
        cardRepo, promptStore, llmClient, searchEngine, contentExtractor, logger);
    auto dailyCardService = std::make_shared<domain::DailyCardService>(
        cardRepo,
        checkInRepo,
        configRepo,
        seedLoader,
        curatorPipeline,
        clock,
        scheduler,
        logger,
        appCancelToken);
    if (auto initRes = dailyCardService->initialize(); !initRes) {
        logger->log(pal::LogLevel::Error, "Main", initRes.error().message);
        scheduler->shutdown();
        return startupFailure(initRes.error());
    }

    auto settingsService =
        std::make_shared<domain::SettingsService>(configRepo, llmClient, dailyCardService);
    auto promptService =
        std::make_shared<domain::PromptService>(promptStore, dailyCardService);
    auto historyService =
        std::make_shared<domain::HistoryService>(cardRepo, dailyCardService);

    // L7 Native Desktop Adapters & L2 Presentation Coordinator
#if defined(_WIN32)
    auto windowManager = std::make_shared<platform::win32::WindowManager>(
        paths->webUiDistDir(), paths->webViewProfileDir(), appLoop, logger);
    auto systemTray = std::make_shared<platform::win32::SystemTray>();
    auto screenMetrics = std::make_shared<platform::win32::ScreenMetrics>();
#else
    auto windowManager = std::make_shared<platform::linux_x11::GtkX11WindowManager>(
        paths->webUiDistDir(), appLoop, logger);
    auto systemTray = std::make_shared<platform::linux_x11::AyatanaSystemTray>(
        paths->resourceDir() / "icons");
    auto screenMetrics = std::make_shared<platform::linux_x11::GdkScreenMetrics>();
#endif
    auto shellCoordinator = std::make_shared<presentation::ShellCoordinator>(
        dailyCardService,
        settingsService,
        promptService,
        historyService,
        shellPrefsStore,
        windowManager,
        systemTray,
        screenMetrics,
        appLoop,
        scheduler,
        appLoop,
        logger,
        appCancelToken);

    if (auto startRes = shellCoordinator->start(); !startRes) {
        logger->log(pal::LogLevel::Error, "Main", startRes.error().message);
        scheduler->shutdown();
        return startupFailure(startRes.error());
    }

    std::weak_ptr<presentation::ShellCoordinator> weakCoord = shellCoordinator;
    instanceGuard.setSecondaryLaunchCallback([weakCoord]() {
        if (auto coord = weakCoord.lock()) {
            coord->activatePrimaryView();
        }
    });

    if (openCardOnLaunch) {
        appLoop->postToMain([weakCoord]() {
            if (auto coord = weakCoord.lock()) {
                coord->activatePrimaryView();
            }
        });
    }

    const int exitCode = appLoop->run();

    logger->log(pal::LogLevel::Info, "Main", "Shutting down DailyCard");
    appCancelSource.cancel();
    shellCoordinator->shutdown();
    scheduler->shutdown();
    return exitCode;
}
