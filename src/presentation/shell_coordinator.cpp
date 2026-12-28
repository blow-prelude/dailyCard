#include "presentation/shell_coordinator.hpp"

#include "presentation/view_model_serializer.hpp"
#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace dailycard::presentation {

pal::Rect ShellGeometry::computePillBounds(const pal::Rect& workArea,
                                           int offsetRight,
                                           int offsetTop) {
    const int minX = workArea.x + 4;
    const int maxX = std::max(minX, workArea.right() - kPillWidth - 4);
    const int minY = workArea.y + 4;
    const int maxY = std::max(minY, workArea.bottom() - kPillHeight - 4);

    const int rawX = workArea.right() - kPillWidth - offsetRight;
    const int rawY = workArea.y + offsetTop;

    pal::Rect out;
    out.x = std::clamp(rawX, minX, maxX);
    out.y = std::clamp(rawY, minY, maxY);
    out.width = kPillWidth;
    out.height = kPillHeight;
    return out;
}

pal::Rect ShellGeometry::computeCardBounds(const pal::Rect& workArea,
                                           const pal::Rect& pillBounds) {
    const int minX = workArea.x + 8;
    const int maxX = std::max(minX, workArea.right() - kCardWidth - 8);
    const int cardX = std::clamp(pillBounds.right() - kCardWidth, minX, maxX);

    int cardY = pillBounds.bottom() + 4;
    if (cardY + kCardHeight > workArea.bottom() - 8) {
        cardY = std::max(workArea.y + 8, pillBounds.y - kCardHeight - 4);
    }

    return pal::Rect{cardX, cardY, kCardWidth, kCardHeight};
}

pal::Rect ShellGeometry::computeSettingsBounds(const pal::Rect& workArea) {
    const int w = std::min(kSettingsWidth, std::max(480, workArea.width - 32));
    const int h = std::min(kSettingsHeight, std::max(360, workArea.height - 32));
    const int x = workArea.x + std::max(0, (workArea.width - w) / 2);
    const int y = workArea.y + std::max(0, (workArea.height - h) / 2);
    return pal::Rect{x, y, w, h};
}

ShellCoordinator::ShellCoordinator(
    std::shared_ptr<domain::IDailyCardService> dailyCardService,
    std::shared_ptr<domain::ISettingsService> settingsService,
    std::shared_ptr<domain::IPromptService> promptService,
    std::shared_ptr<domain::IHistoryService> historyService,
    std::shared_ptr<ports::IShellPreferencesStore> preferencesStore,
    std::shared_ptr<pal::IWindowManager> windowManager,
    std::shared_ptr<pal::ISystemTray> systemTray,
    std::shared_ptr<pal::IScreenMetrics> screenMetrics,
    std::shared_ptr<pal::IMainThreadDispatcher> mainDispatcher,
    std::shared_ptr<pal::ITaskScheduler> scheduler,
    std::shared_ptr<pal::IApplicationLoop> appLoop,
    std::shared_ptr<pal::ILogger> logger,
    CancelToken appCancelToken,
    std::chrono::milliseconds dragSaveDebounce)
    : dailyCardService_(std::move(dailyCardService)),
      settingsService_(std::move(settingsService)),
      promptService_(std::move(promptService)),
      historyService_(std::move(historyService)),
      preferencesStore_(std::move(preferencesStore)),
      windowManager_(std::move(windowManager)),
      systemTray_(std::move(systemTray)),
      screenMetrics_(std::move(screenMetrics)),
      mainDispatcher_(std::move(mainDispatcher)),
      scheduler_(std::move(scheduler)),
      appLoop_(std::move(appLoop)),
      logger_(std::move(logger)),
      appCancelToken_(std::move(appCancelToken)),
      dragSaveDebounce_(dragSaveDebounce) {
    ipcRouter_ = std::make_unique<JsonIpcRouter>(
        *this,
        dailyCardService_,
        settingsService_,
        promptService_,
        historyService_,
        scheduler_,
        mainDispatcher_,
        appCancelToken_,
        [this](const SurfaceRpcSession* s) { return isSurfaceSessionActive(s); });
}

ShellCoordinator::~ShellCoordinator() {
    shutdown();
}

VoidResult ShellCoordinator::start() {
    if (started_) {
        return VoidResult::ok();
    }

    auto prefRes = preferencesStore_->loadPreferences();
    if (!prefRes) {
        return Unexpected(prefRes.error());
    }
    prefs_ = *prefRes;

    auto domRes = dailyCardService_->getSnapshot();
    if (!domRes) {
        return Unexpected(domRes.error());
    }
    currentDomain_ = std::move(*domRes);
    cardVisible_ = false;

    const pal::Rect workArea = screenMetrics_->getPrimaryWorkArea();
    const pal::Rect pillRect =
        ShellGeometry::computePillBounds(workArea, prefs_.pillOffsetRight, prefs_.pillOffsetTop);
    const pal::Rect cardRect = ShellGeometry::computeCardBounds(workArea, pillRect);

    pal::WindowCreateSpec pillSpec;
    pillSpec.role = pal::SurfaceRole::FloatingPill;
    pillSpec.title = "DailyCard";
    pillSpec.initialBounds = pillRect;
    pillSpec.resizable = false;
    pillSpec.visibleOnCreate = !prefs_.minimizedToTray;

    auto pillSurfaceRes = windowManager_->createSurface(pillSpec);
    if (!pillSurfaceRes) {
        return Unexpected(pillSurfaceRes.error());
    }
    pillSurface_ = std::move(*pillSurfaceRes);
    pillSession_ = std::make_shared<SurfaceRpcSession>();
    bindSurfaceRpc(*pillSurface_, pillSession_);
    auto navPill = pillSurface_->webView().navigateToRoute("#/pill");
    if (!navPill) {
        return Unexpected(navPill.error());
    }

    pal::WindowCreateSpec cardSpec;
    cardSpec.role = pal::SurfaceRole::CardPopover;
    cardSpec.title = "DailyCard Popover";
    cardSpec.initialBounds = cardRect;
    cardSpec.resizable = false;
    cardSpec.visibleOnCreate = false;

    auto cardSurfaceRes = windowManager_->createSurface(cardSpec);
    if (!cardSurfaceRes) {
        return Unexpected(cardSurfaceRes.error());
    }
    cardSurface_ = std::move(*cardSurfaceRes);
    cardSession_ = std::make_shared<SurfaceRpcSession>();
    bindSurfaceRpc(*cardSurface_, cardSession_);

    std::weak_ptr<ShellCoordinator> weakSelf = shared_from_this();
    pillSurface_->setCloseRequestedCallback([weakSelf]() {
        if (auto self = weakSelf.lock()) {
            (void)self->setMinimizedToTray(true);
        }
        return true;
    });
    cardSurface_->setCloseRequestedCallback([weakSelf]() {
        if (auto self = weakSelf.lock()) {
            (void)self->setCardVisible(false);
        }
        return true;
    });
    cardSurface_->setFocusLostCallback([weakSelf]() {
        if (auto self = weakSelf.lock()) {
            if (self->cardVisible_) {
                (void)self->setCardVisible(false);
            }
        }
    });

    auto navCard = cardSurface_->webView().navigateToRoute("#/card");
    if (!navCard) {
        return Unexpected(navCard.error());
    }

    const pal::TrayIconState initTrayIcon = currentDomain_.checkedInToday
                                                ? pal::TrayIconState::CheckedIn
                                                : pal::TrayIconState::Unchecked;
    auto trayRes = systemTray_->initialize(initTrayIcon, "DailyCard · 每日技术拾遗");
    if (!trayRes) {
        return Unexpected(trayRes.error());
    }
    systemTray_->setMenuActionCallback([weakSelf](const std::string& itemId) {
        if (auto self = weakSelf.lock()) {
            self->handleTrayAction(itemId);
        }
    });

    dailyCardService_->subscribeEvents(shared_from_this());
    started_ = true;

    (void)commitAndBroadcastState();
    return VoidResult::ok();
}

Result<ShellViewState> ShellCoordinator::getShellState() const {
    ShellViewState s;
    s.stateVersion = stateVersion_;
    s.domain = currentDomain_;
    s.minimizedToTray = prefs_.minimizedToTray;
    s.cardVisible = !prefs_.minimizedToTray && cardVisible_;
    return s;
}

Result<ShellViewState> ShellCoordinator::toggleCardVisible() {
    return setCardVisible(!cardVisible_);
}

Result<ShellViewState> ShellCoordinator::setCardVisible(bool visible) {
    if (visible && prefs_.minimizedToTray) {
        prefs_.minimizedToTray = false;
        (void)preferencesStore_->savePreferences(prefs_);
    }
    cardVisible_ = visible;
    return commitAndBroadcastState();
}

Result<ShellViewState> ShellCoordinator::setMinimizedToTray(
    bool minimized, std::optional<bool> openCardOnRestore) {
    prefs_.minimizedToTray = minimized;
    if (minimized) {
        cardVisible_ = false;
    } else if (openCardOnRestore.has_value()) {
        cardVisible_ = *openCardOnRestore;
    }
    (void)preferencesStore_->savePreferences(prefs_);
    return commitAndBroadcastState();
}

Result<ShellViewState> ShellCoordinator::applyDomainUpdate(
    const domain::DomainSnapshot& domainSnap,
    std::optional<bool> forceCardVisible) {
    // Discard stale out-of-order domain revisions while still honoring explicit UI changes.
    if (domainSnap.domainRevision >= currentDomain_.domainRevision) {
        currentDomain_ = domainSnap;
    }
    if (forceCardVisible.has_value()) {
        cardVisible_ = *forceCardVisible;
    }
    if (prefs_.minimizedToTray) {
        cardVisible_ = false;
    }
    return commitAndBroadcastState();
}

void ShellCoordinator::activatePrimaryView() {
    prefs_.minimizedToTray = false;
    cardVisible_ = true;
    (void)preferencesStore_->savePreferences(prefs_);
    (void)commitAndBroadcastState();
    if (cardSurface_ != nullptr) {
        cardSurface_->presentAndFocus();
    }
}

VoidResult ShellCoordinator::openSettingsSurface(domain::SettingsTab tab) {
    if (settingsSurface_ != nullptr) {
        settingsSurface_->presentAndFocus();
        settingsSurface_->webView().pushServerEvent(
            ViewModelSerializer::serializeOpenTabEventJson(tab));
        return VoidResult::ok();
    }

    const pal::Rect workArea = screenMetrics_->getPrimaryWorkArea();
    pal::WindowCreateSpec spec;
    spec.role = pal::SurfaceRole::SettingsDialog;
    spec.title = "DailyCard · 设置与足迹";
    spec.initialBounds = ShellGeometry::computeSettingsBounds(workArea);
    spec.resizable = true;
    spec.visibleOnCreate = true;

    auto surfRes = windowManager_->createSurface(spec);
    if (!surfRes) {
        return Unexpected(surfRes.error());
    }

    settingsSurface_ = std::move(*surfRes);
    settingsSession_ = std::make_shared<SurfaceRpcSession>();
    bindSurfaceRpc(*settingsSurface_, settingsSession_);

    std::weak_ptr<ShellCoordinator> weakSelf = shared_from_this();
    settingsSurface_->setCloseRequestedCallback([weakSelf]() -> bool {
        if (auto self = weakSelf.lock()) {
            self->closeSettingsSurface();
        }
        return true;
    });

    const std::string route =
        std::string("#/settings?tab=") + ViewModelSerializer::settingsTabToString(tab);
    auto navRes = settingsSurface_->webView().navigateToRoute(route);
    if (!navRes) {
        closeSettingsSurface();
        return Unexpected(navRes.error());
    }

    settingsSurface_->presentAndFocus();
    return VoidResult::ok();
}

bool ShellCoordinator::beginPillDrag(int x, int y) {
    if (!pillSurface_ || !pillSurface_->isVisible() ||
        x >= ShellGeometry::kPillWidth || y >= ShellGeometry::kPillHeight) {
        return false;
    }
    return pillSurface_->beginMouseDrag(x, y, [weak = weak_from_this()](int dx, int dy) {
        if (auto self = weak.lock()) self->movePillBy(dx, dy);
    });
}

void ShellCoordinator::movePillBy(int dx, int dy) {
    if (pillSurface_ == nullptr) {
        return;
    }

    const pal::Rect cur = pillSurface_->getBounds();
    const int targetCenterX = cur.x + dx + ShellGeometry::kPillWidth / 2;
    const int targetCenterY = cur.y + dy + ShellGeometry::kPillHeight / 2;
    const pal::Rect workArea = screenMetrics_->getWorkAreaAtPoint(targetCenterX, targetCenterY);

    const int minX = workArea.x + 4;
    const int maxX = std::max(minX, workArea.right() - ShellGeometry::kPillWidth - 4);
    const int minY = workArea.y + 4;
    const int maxY = std::max(minY, workArea.bottom() - ShellGeometry::kPillHeight - 4);

    const int newX = std::clamp(cur.x + dx, minX, maxX);
    const int newY = std::clamp(cur.y + dy, minY, maxY);
    if (newX == cur.x && newY == cur.y) return;

    pillSurface_->setPosition(newX, newY);
    const pal::Rect updatedPill{newX, newY, ShellGeometry::kPillWidth, ShellGeometry::kPillHeight};

    if (cardVisible_ && cardSurface_ != nullptr) {
        const pal::Rect cardRect = ShellGeometry::computeCardBounds(workArea, updatedPill);
        cardSurface_->setPosition(cardRect.x, cardRect.y);
    }

    prefs_.pillOffsetRight = std::max(0, workArea.right() - updatedPill.right());
    prefs_.pillOffsetTop = std::max(0, updatedPill.y - workArea.y);

    if (scheduler_ != nullptr) {
        if (dragSaveTimerId_ != 0) {
            scheduler_->cancelTimer(dragSaveTimerId_);
        }
        const ports::ShellPreferences snapshotPrefs = prefs_;
        auto store = preferencesStore_;
        dragSaveTimerId_ = scheduler_->scheduleAfter(
            dragSaveDebounce_, [store, snapshotPrefs]() { (void)store->savePreferences(snapshotPrefs); });
    }
}

void ShellCoordinator::shutdown() {
    if (dragSaveTimerId_ != 0 && scheduler_ != nullptr) {
        scheduler_->cancelTimer(dragSaveTimerId_);
        dragSaveTimerId_ = 0;
        (void)preferencesStore_->savePreferences(prefs_);
    }

    closeSettingsSurface();

    if (cardSession_ != nullptr) {
        cardSession_->close();
        cardSession_.reset();
    }
    if (cardSurface_ != nullptr) {
        cardSurface_->hide();
        cardSurface_.reset();
    }

    if (pillSession_ != nullptr) {
        pillSession_->close();
        pillSession_.reset();
    }
    if (pillSurface_ != nullptr) {
        pillSurface_->hide();
        pillSurface_.reset();
    }

    started_ = false;
}

void ShellCoordinator::onDomainSnapshotUpdated(const domain::DomainSnapshot& snapshot) {
    std::weak_ptr<ShellCoordinator> weakSelf = shared_from_this();
    mainDispatcher_->postToMain([weakSelf, snapshot]() {
        auto self = weakSelf.lock();
        if (!self || !self->started_) {
            return;
        }
        if (snapshot.domainRevision < self->currentDomain_.domainRevision) {
            return;
        }
        self->currentDomain_ = snapshot;
        (void)self->commitAndBroadcastState();
    });
}

void ShellCoordinator::onDailyCycleRollover(const domain::DomainSnapshot& snapshot) {
    std::weak_ptr<ShellCoordinator> weakSelf = shared_from_this();
    mainDispatcher_->postToMain([weakSelf, snapshot]() {
        auto self = weakSelf.lock();
        if (!self || !self->started_) {
            return;
        }
        if (snapshot.domainRevision >= self->currentDomain_.domainRevision) {
            self->currentDomain_ = snapshot;
        }
        if (self->prefs_.minimizedToTray) {
            self->prefs_.minimizedToTray = false;
            (void)self->preferencesStore_->savePreferences(self->prefs_);
        }
        (void)self->commitAndBroadcastState();
    });
}

bool ShellCoordinator::isSurfaceSessionActive(const SurfaceRpcSession* session) const noexcept {
    if (session == nullptr || !session->alive.load(std::memory_order_acquire)) {
        return false;
    }
    return (pillSession_.get() == session) || (cardSession_.get() == session) ||
           (settingsSession_.get() == session);
}

ShellViewState ShellCoordinator::commitAndBroadcastState() {
    ShellViewState state;
    state.stateVersion = ++stateVersion_;
    state.domain = currentDomain_;
    state.minimizedToTray = prefs_.minimizedToTray;
    state.cardVisible = !prefs_.minimizedToTray && cardVisible_;

    syncWindowsAndTray(state);

    const std::string evtJson = ViewModelSerializer::serializeStateUpdatedEventJson(state);
    if (pillSurface_ != nullptr) {
        pillSurface_->webView().pushServerEvent(evtJson);
    }
    if (cardSurface_ != nullptr) {
        cardSurface_->webView().pushServerEvent(evtJson);
    }
    if (settingsSurface_ != nullptr) {
        settingsSurface_->webView().pushServerEvent(evtJson);
    }

    return state;
}

void ShellCoordinator::syncWindowsAndTray(const ShellViewState& state) {
    if (pillSurface_ != nullptr) {
        if (!state.minimizedToTray) {
            if (!pillSurface_->isVisible()) {
                pillSurface_->show();
            }
        } else if (pillSurface_->isVisible()) {
            pillSurface_->hide();
        }
    }

    if (cardSurface_ != nullptr) {
        if (state.cardVisible) {
            const pal::Rect pillBounds = pillSurface_ != nullptr ? pillSurface_->getBounds()
                                                                 : pal::Rect{};
            const pal::Rect workArea =
                screenMetrics_->getWorkAreaAtPoint(pillBounds.x, pillBounds.y);
            const pal::Rect cardRect = ShellGeometry::computeCardBounds(workArea, pillBounds);
            cardSurface_->setPosition(cardRect.x, cardRect.y);
            if (!cardSurface_->isVisible()) {
                cardSurface_->show();
                cardSurface_->presentAndFocus();
            }
        } else if (cardSurface_->isVisible()) {
            cardSurface_->hide();
        }
    }

    if (systemTray_ != nullptr) {
        systemTray_->setIconState(state.domain.checkedInToday ? pal::TrayIconState::CheckedIn
                                                              : pal::TrayIconState::Unchecked);
        std::vector<pal::TrayMenuItem> menu{
            {"open_today", "展开今日知识卡", true, false},
            {"toggle_pill",
             state.minimizedToTray ? "在桌面右上角显示悬浮窗" : "收纳悬浮窗至托盘",
             true,
             false},
            {"sep_1", "", true, true},
            {"open_footprint",
             "学习足迹与缓冲槽（待推 " + std::to_string(state.domain.bufferedCount) + " 张）",
             true,
             false},
            {"open_settings", "接口与偏好设置…", true, false},
            {"sep_2", "", true, true},
            {"quit", "退出 DailyCard", true, false}
        };
        systemTray_->setMenu(menu);
    }
}

void ShellCoordinator::bindSurfaceRpc(pal::IWindowSurface& surface,
                                      std::shared_ptr<const SurfaceRpcSession> session) {
    surface.webView().bindAsyncRpc(
        [this, session = std::move(session)](const std::string& reqJson,
                                             pal::IWebViewHost::AsyncReplyFn reply) {
            ipcRouter_->handleRpc(reqJson, session, std::move(reply));
        });
}

void ShellCoordinator::closeSettingsSurface() {
    if (settingsSession_ != nullptr) {
        settingsSession_->close();
        settingsSession_.reset();
    }
    if (settingsSurface_ != nullptr) {
        settingsSurface_->hide();
        settingsSurface_.reset();
    }
}

void ShellCoordinator::handleTrayAction(const std::string& itemId) {
    if (itemId == "open_today") {
        activatePrimaryView();
    } else if (itemId == "toggle_pill") {
        (void)setMinimizedToTray(!prefs_.minimizedToTray);
    } else if (itemId == "open_footprint") {
        (void)openSettingsSurface(domain::SettingsTab::Footprint);
    } else if (itemId == "open_settings") {
        (void)openSettingsSurface(domain::SettingsTab::Config);
    } else if (itemId == "quit" && appLoop_ != nullptr) {
        appLoop_->quit();
    }
}

} // namespace dailycard::presentation
