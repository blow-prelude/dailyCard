#include "dailycard/common/cancel_token.hpp"
#include "domain/curator_pipeline.hpp"
#include "domain/daily_card_service.hpp"
#include "gateway/anthropic_llm_client.hpp"
#include "gateway/composite_web_search_engine.hpp"
#include "gateway/lexbor_content_extractor.hpp"
#include "infra/cpr_http_client.hpp"
#include "infra/local_secret_obfuscator.hpp"
#include "infra/spdlog_logger.hpp"
#include "infra/system_clock.hpp"
#include "infra/thread_pool_scheduler.hpp"
#include "persistence/asset_stores.hpp"
#include "persistence/database_manager.hpp"
#include "persistence/sqlite_repositories.hpp"
#include "platform/linux_x11/ayatana_system_tray.hpp"
#include "platform/linux_x11/flock_single_instance.hpp"
#include "platform/linux_x11/gdk_screen_metrics.hpp"
#include "platform/linux_x11/gtk_application_loop.hpp"
#include "platform/linux_x11/gtk_x11_window_surface.hpp"
#include "platform/linux_x11/xdg_platform_paths.hpp"
#include "presentation/shell_coordinator.hpp"

#include <cstring>
#include <iostream>
#include <memory>

int main(int argc, char** argv) {
    using namespace dailycard;

    bool openCardOnLaunch = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--open-card") == 0) {
            openCardOnLaunch = true;
        }
    }

    auto paths = std::make_shared<platform::linux_x11::XdgPlatformPaths>();
    if (auto dirRes = paths->ensureDirectoriesExist(); !dirRes) {
        std::cerr << "[DailyCard] Failed creating XDG directories: "
                  << dirRes.error().message << "\n";
        return 1;
    }

    auto appLoop = std::make_shared<platform::linux_x11::GtkApplicationLoop>();
    if (auto gtkRes = appLoop->initialize(argc, argv); !gtkRes) {
        std::cerr << "[DailyCard] " << gtkRes.error().message << "\n";
        return 1;
    }

    platform::linux_x11::FlockSingleInstanceGuard instanceGuard("dailycard");
    auto acquireRes = instanceGuard.tryAcquirePrimaryInstance();
    if (!acquireRes) {
        std::cerr << "[DailyCard] Single-instance check failed: "
                  << acquireRes.error().message << "\n";
        return 1;
    }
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
    auto httpClient = std::make_shared<infra::CprHttpClient>();
    auto scheduler = std::make_shared<infra::ThreadPoolScheduler>(2);
    auto secretObfuscator = std::make_shared<infra::LocalSecretObfuscator>();

    logger->log(pal::LogLevel::Info,
                "Main",
                "Starting DailyCard desktop host (log=" +
                    (paths->cacheDir() / "logs" / "dailycard.log").string() +
                    ", db=" + (paths->dataDir() / "dailycard.db").string() + ")");

    // L4 Persistence
    auto dbManager = std::make_shared<persistence::DatabaseManager>(*paths);
    if (auto dbRes = dbManager->initialize(clock->utcNowIso8601()); !dbRes) {
        logger->log(pal::LogLevel::Error, "Main", dbRes.error().message);
        scheduler->shutdown();
        return 1;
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
        std::make_shared<gateway::CompositeWebSearchEngine>(httpClient, logger);
    auto contentExtractor =
        std::make_shared<gateway::LexborContentExtractor>(httpClient, logger);
    auto llmClient = std::make_shared<gateway::AnthropicLlmClient>(httpClient, logger);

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
        return 1;
    }

    auto settingsService =
        std::make_shared<domain::SettingsService>(configRepo, llmClient, dailyCardService);
    auto promptService =
        std::make_shared<domain::PromptService>(promptStore, dailyCardService);
    auto historyService =
        std::make_shared<domain::HistoryService>(cardRepo, dailyCardService);

    // L7 Linux Native Desktop Adapters & L2 Presentation Coordinator
    auto windowManager = std::make_shared<platform::linux_x11::GtkX11WindowManager>(
        paths->webUiDistDir(), appLoop, logger);
    auto systemTray = std::make_shared<platform::linux_x11::AyatanaSystemTray>(
        paths->resourceDir() / "icons");
    auto screenMetrics = std::make_shared<platform::linux_x11::GdkScreenMetrics>();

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
        return 1;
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
