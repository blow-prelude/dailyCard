#pragma once

#include "dailycard/common/cancel_token.hpp"
#include "dailycard/domain/services.hpp"
#include "dailycard/pal/i_application_loop.hpp"
#include "dailycard/pal/i_logger.hpp"
#include "dailycard/pal/i_screen_metrics.hpp"
#include "dailycard/pal/i_system_tray.hpp"
#include "dailycard/pal/i_task_scheduler.hpp"
#include "dailycard/pal/i_window_system.hpp"
#include "dailycard/ports/i_shell_preferences_store.hpp"
#include "dailycard/presentation/i_shell_controller.hpp"
#include "presentation/json_ipc_router.hpp"
#include <chrono>
#include <cstdint>
#include <memory>

namespace dailycard::presentation {

struct ShellGeometry {
    static constexpr int kPillWidth = 168;
    static constexpr int kPillHeight = 52;
    static constexpr int kCardWidth = 456;
    static constexpr int kCardHeight = 384;
    static constexpr int kSettingsWidth = 760;
    static constexpr int kSettingsHeight = 540;

    static pal::Rect computePillBounds(const pal::Rect& workArea, int offsetRight, int offsetTop);
    static pal::Rect computeCardBounds(const pal::Rect& workArea, const pal::Rect& pillBounds);
    static pal::Rect computeSettingsBounds(const pal::Rect& workArea);
};

class ShellCoordinator final : public IShellController,
                               public domain::IDomainEventListener,
                               public std::enable_shared_from_this<ShellCoordinator> {
public:
    ShellCoordinator(std::shared_ptr<domain::IDailyCardService> dailyCardService,
                     std::shared_ptr<domain::ISettingsService> settingsService,
                     std::shared_ptr<domain::IPromptService> promptService,
                     std::shared_ptr<domain::IHistoryService> historyService,
                     std::shared_ptr<ports::IShellPreferencesStore> preferencesStore,
                     std::shared_ptr<pal::IWindowManager> windowManager,
                     std::shared_ptr<pal::ISystemTray> systemTray,
                     std::shared_ptr<pal::IScreenMetrics> screenMetrics,
                     std::shared_ptr<pal::IMainThreadDispatcher> mainDispatcher,
                     std::shared_ptr<pal::ITaskScheduler> scheduler,
                     std::shared_ptr<pal::IApplicationLoop> appLoop = nullptr,
                     std::shared_ptr<pal::ILogger> logger = nullptr,
                     CancelToken appCancelToken = {},
                     std::chrono::milliseconds dragSaveDebounce = std::chrono::milliseconds(500));
    ~ShellCoordinator() override;

    // IShellController
    VoidResult start() override;
    Result<ShellViewState> getShellState() const override;
    Result<ShellViewState> toggleCardVisible() override;
    Result<ShellViewState> setCardVisible(bool visible) override;
    Result<ShellViewState> setMinimizedToTray(
        bool minimized, std::optional<bool> openCardOnRestore = std::nullopt) override;
    Result<ShellViewState> applyDomainUpdate(
        const domain::DomainSnapshot& domainSnap,
        std::optional<bool> forceCardVisible = std::nullopt) override;

    void activatePrimaryView() override;
    VoidResult openSettingsSurface(domain::SettingsTab tab) override;
    bool beginPillDrag(int x, int y) override;
    void movePillBy(int dx, int dy) override;
    void shutdown() override;

    // domain::IDomainEventListener
    void onDomainSnapshotUpdated(const domain::DomainSnapshot& snapshot) override;
    void onDailyCycleRollover(const domain::DomainSnapshot& snapshot) override;

    bool isSurfaceSessionActive(const SurfaceRpcSession* session) const noexcept;

private:
    ShellViewState commitAndBroadcastState();
    void syncWindowsAndTray(const ShellViewState& state);
    void bindSurfaceRpc(pal::IWindowSurface& surface,
                        std::shared_ptr<const SurfaceRpcSession> session);
    void closeSettingsSurface();
    void handleTrayAction(const std::string& itemId);

    std::shared_ptr<domain::IDailyCardService> dailyCardService_;
    std::shared_ptr<domain::ISettingsService> settingsService_;
    std::shared_ptr<domain::IPromptService> promptService_;
    std::shared_ptr<domain::IHistoryService> historyService_;
    std::shared_ptr<ports::IShellPreferencesStore> preferencesStore_;
    std::shared_ptr<pal::IWindowManager> windowManager_;
    std::shared_ptr<pal::ISystemTray> systemTray_;
    std::shared_ptr<pal::IScreenMetrics> screenMetrics_;
    std::shared_ptr<pal::IMainThreadDispatcher> mainDispatcher_;
    std::shared_ptr<pal::ITaskScheduler> scheduler_;
    std::shared_ptr<pal::IApplicationLoop> appLoop_;
    std::shared_ptr<pal::ILogger> logger_;
    CancelToken appCancelToken_;
    std::chrono::milliseconds dragSaveDebounce_;

    std::unique_ptr<JsonIpcRouter> ipcRouter_;

    std::unique_ptr<pal::IWindowSurface> pillSurface_;
    std::shared_ptr<SurfaceRpcSession> pillSession_;

    std::unique_ptr<pal::IWindowSurface> cardSurface_;
    std::shared_ptr<SurfaceRpcSession> cardSession_;

    std::unique_ptr<pal::IWindowSurface> settingsSurface_;
    std::shared_ptr<SurfaceRpcSession> settingsSession_;

    ports::ShellPreferences prefs_{};
    domain::DomainSnapshot currentDomain_{};
    bool cardVisible_{false};
    std::uint64_t stateVersion_{0};
    pal::TimerTaskId dragSaveTimerId_{0};
    bool started_{false};
};

} // namespace dailycard::presentation
