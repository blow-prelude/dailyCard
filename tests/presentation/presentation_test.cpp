#include "presentation/shell_coordinator.hpp"
#include "presentation/view_model_serializer.hpp"

#include <deque>
#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <map>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace dailycard::presentation::testing {

namespace {

using ::testing::_;
using ::testing::Invoke;
using ::testing::Return;

class FakeWebViewHost final : public pal::IWebViewHost {
public:
    VoidResult navigateToRoute(const std::string& hashRoute) override {
        lastRoute = hashRoute;
        return VoidResult::ok();
    }
    void bindAsyncRpc(RpcRequestHandler h) override { rpcHandler = std::move(h); }
    void pushServerEvent(const std::string& eventJson) override {
        pushedEvents.push_back(eventJson);
    }

    std::string lastRoute;
    RpcRequestHandler rpcHandler;
    std::vector<std::string> pushedEvents;
};

struct SurfaceRecord {
    pal::SurfaceRole role;
    pal::Rect bounds;
    bool visible{false};
    int focusCount{0};
    std::function<void()> onFocusLost;
    std::function<bool()> onCloseRequested;
    std::function<void(int, int)> dragBy;
    FakeWebViewHost webView;
    bool destroyed{false};
};

class FakeWindowSurface final : public pal::IWindowSurface {
public:
    explicit FakeWindowSurface(std::shared_ptr<SurfaceRecord> rec) : rec_(std::move(rec)) {}
    ~FakeWindowSurface() override { rec_->destroyed = true; }

    void show() override { rec_->visible = true; }
    void hide() override { rec_->visible = false; }
    void presentAndFocus() override {
        rec_->visible = true;
        ++rec_->focusCount;
    }
    bool isVisible() const override { return rec_->visible; }
    void setPosition(int x, int y) override {
        rec_->bounds.x = x;
        rec_->bounds.y = y;
    }
    void moveBy(int dx, int dy) override {
        rec_->bounds.x += dx;
        rec_->bounds.y += dy;
    }
    pal::Rect getBounds() const override { return rec_->bounds; }
    bool beginMouseDrag(int x, int y, std::function<void(int, int)> dragBy) override {
        EXPECT_EQ(x, 74);
        EXPECT_EQ(y, 25);
        rec_->dragBy = std::move(dragBy);
        return true;
    }
    void setFocusLostCallback(std::function<void()> cb) override {
        rec_->onFocusLost = std::move(cb);
    }
    void setCloseRequestedCallback(std::function<bool()> cb) override {
        rec_->onCloseRequested = std::move(cb);
    }
    pal::IWebViewHost& webView() override { return rec_->webView; }

private:
    std::shared_ptr<SurfaceRecord> rec_;
};

class FakeWindowManager final : public pal::IWindowManager {
public:
    Result<std::unique_ptr<pal::IWindowSurface>> createSurface(
        const pal::WindowCreateSpec& spec) override {
        auto rec = std::make_shared<SurfaceRecord>();
        rec->role = spec.role;
        rec->bounds = spec.initialBounds;
        rec->visible = spec.visibleOnCreate;
        created.push_back(rec);
        return std::unique_ptr<pal::IWindowSurface>(std::make_unique<FakeWindowSurface>(rec));
    }

    std::vector<std::shared_ptr<SurfaceRecord>> created;
};

class FakeSystemTray final : public pal::ISystemTray {
public:
    VoidResult initialize(pal::TrayIconState initialState, const std::string& tip) override {
        iconState = initialState;
        tooltip = tip;
        return VoidResult::ok();
    }
    void setIconState(pal::TrayIconState state) override { iconState = state; }
    void setMenu(const std::vector<pal::TrayMenuItem>& items) override { menu = items; }
    void setMenuActionCallback(std::function<void(const std::string&)> cb) override {
        onAction = std::move(cb);
    }

    pal::TrayIconState iconState{pal::TrayIconState::Unchecked};
    std::string tooltip;
    std::vector<pal::TrayMenuItem> menu;
    std::function<void(const std::string&)> onAction;
};

class FakeScreenMetrics final : public pal::IScreenMetrics {
public:
    pal::Rect workArea{0, 28, 1920, 1052}; // Ubuntu GNOME top bar deducted

    pal::Rect getPrimaryWorkArea() const override { return workArea; }
    pal::Rect getWorkAreaAtPoint(int, int) const override { return workArea; }
    double getScaleFactor() const override { return 1.0; }
};

class FakeMainDispatcher final : public pal::IMainThreadDispatcher {
public:
    void postToMain(std::function<void()> task) override { queue.push_back(std::move(task)); }
    bool isMainThread() const noexcept override { return true; }

    void drainMain() {
        while (!queue.empty()) {
            auto fn = std::move(queue.front());
            queue.pop_front();
            fn();
        }
    }

    std::deque<std::function<void()>> queue;
};

class FakeScheduler final : public pal::ITaskScheduler {
public:
    void postBackground(std::function<void()> task) override { bg.push_back(std::move(task)); }
    pal::TimerTaskId scheduleAfter(std::chrono::milliseconds,
                                   std::function<void()> task) override {
        const auto id = nextId++;
        timers[id] = std::move(task);
        return id;
    }
    pal::TimerTaskId scheduleEvery(std::chrono::milliseconds,
                                   std::function<void()> task) override {
        const auto id = nextId++;
        timers[id] = std::move(task);
        return id;
    }
    void cancelTimer(pal::TimerTaskId id) override { timers.erase(id); }
    void shutdown() override {
        bg.clear();
        timers.clear();
    }

    void drainBg() {
        while (!bg.empty()) {
            auto fn = std::move(bg.front());
            bg.pop_front();
            fn();
        }
    }

    pal::TimerTaskId nextId{1};
    std::deque<std::function<void()>> bg;
    std::map<pal::TimerTaskId, std::function<void()>> timers;
};

class FakePrefsStore final : public ports::IShellPreferencesStore {
public:
    ports::ShellPreferences prefs{};
    Result<ports::ShellPreferences> loadPreferences() override { return prefs; }
    VoidResult savePreferences(const ports::ShellPreferences& p) override {
        prefs = p;
        return VoidResult::ok();
    }
};

class MockDailyCardService : public domain::IDailyCardService {
public:
    MOCK_METHOD(VoidResult, initialize, (), (override));
    MOCK_METHOD(Result<domain::DomainSnapshot>, getSnapshot, (), (const, override));
    MOCK_METHOD(Result<domain::DomainSnapshot>,
                markCardKnown,
                (const std::string&),
                (override));
    MOCK_METHOD(Result<domain::DomainSnapshot>,
                consumeCardWithCheckIn,
                (const std::string&),
                (override));
    MOCK_METHOD(Result<domain::DomainSnapshot>, triggerReplenish, (), (override));
    MOCK_METHOD(void,
                subscribeEvents,
                (std::shared_ptr<domain::IDomainEventListener>),
                (override));
};

class MockSettingsService : public domain::ISettingsService {
public:
    MOCK_METHOD(Result<domain::AppSettings>, getSettings, (), (const, override));
    MOCK_METHOD(Result<domain::AppSettings>,
                saveSettings,
                (const domain::AppSettings&),
                (override));
    MOCK_METHOD(Result<domain::ConnectionTestReport>,
                testConnection,
                (const domain::LlmConfig&, const CancelToken&),
                (override));
};

class MockPromptService : public domain::IPromptService {
public:
    MOCK_METHOD(Result<domain::PromptCatalog>, getCatalog, (), (const, override));
    MOCK_METHOD(Result<domain::PromptCatalog>,
                selectTemplate,
                (const std::string&),
                (override));
    MOCK_METHOD(Result<domain::PromptCatalog>,
                createTemplate,
                (const std::string&, const std::string&, bool),
                (override));
    MOCK_METHOD(Result<domain::PromptCatalog>,
                updateTemplate,
                (const std::string&, const std::string&, const std::string&),
                (override));
    MOCK_METHOD(Result<domain::PromptCatalog>,
                deleteTemplate,
                (const std::string&),
                (override));
};

class MockHistoryService : public domain::IHistoryService {
public:
    MOCK_METHOD(Result<std::vector<domain::HistoryItem>>,
                listHistory,
                (const domain::HistoryFilter&),
                (const, override));
    MOCK_METHOD(Result<domain::DomainSnapshot>, restoreCard, (const std::string&), (override));
};

domain::DomainSnapshot makeSampleDomainSnapshot(std::uint64_t rev, bool checkedIn) {
    domain::DomainSnapshot d;
    d.domainRevision = rev;
    d.cycleId = "2026-11-27";
    d.checkedInToday = checkedIn;
    d.pillState =
        checkedIn ? domain::PillVisualState::CheckedIn : domain::PillVisualState::Unchecked;
    d.bufferedCount = 9;
    d.learnedTotalCount = checkedIn ? 1 : 0;
    d.streakDays = checkedIn ? 1 : 0;
    d.currentCard = domain::Card{"seed-g1-1",
                                 "seed-cpp-move",
                                 "C++ · 异常安全",
                                 1,
                                 3,
                                 "为什么需要 noexcept？",
                                 "测试正文内容。",
                                 60,
                                 "cpp.noexcept",
                                 "https://en.cppreference.com"};
    return d;
}

} // namespace

TEST(ShellGeometryTest, ClampsToWorkAreaAndFlipsCardUpwardNearBottomEdge) {
    const pal::Rect work1080{0, 28, 1920, 1052};
    const auto pillTopRight = ShellGeometry::computePillBounds(work1080, 24, 48);
    EXPECT_EQ(pillTopRight.x, 1920 - 168 - 24);
    EXPECT_EQ(pillTopRight.y, 28 + 48);

    const auto cardBelow = ShellGeometry::computeCardBounds(work1080, pillTopRight);
    EXPECT_EQ(cardBelow.y, pillTopRight.bottom() + 4);

    // Drag pill near bottom of 2560x1440 monitor -> card MUST flip above pill!
    const pal::Rect work1440{0, 0, 2560, 1440};
    const auto pillBottom = ShellGeometry::computePillBounds(work1440, 24, 1320);
    const auto cardFlipped = ShellGeometry::computeCardBounds(work1440, pillBottom);
    EXPECT_EQ(cardFlipped.y, pillBottom.y - ShellGeometry::kCardHeight - 4);
}

TEST(ShellCoordinatorTest, NativePillDragMovesBothAxesClampsToDesktopAndRestoresTheLastPoint) {
    auto daily = std::make_shared<MockDailyCardService>();
    auto store = std::make_shared<FakePrefsStore>();
    auto windows = std::make_shared<FakeWindowManager>();
    auto screen = std::make_shared<FakeScreenMetrics>();
    auto scheduler = std::make_shared<FakeScheduler>();
    EXPECT_CALL(*daily, getSnapshot()).WillOnce(Return(makeSampleDomainSnapshot(1, false)));
    EXPECT_CALL(*daily, subscribeEvents(_)).Times(1);
    auto shell = std::make_shared<ShellCoordinator>(
        daily, std::make_shared<MockSettingsService>(), std::make_shared<MockPromptService>(),
        std::make_shared<MockHistoryService>(), store, windows, std::make_shared<FakeSystemTray>(),
        screen, std::make_shared<FakeMainDispatcher>(), scheduler);
    ASSERT_TRUE(shell->start());
    const auto pill = windows->created[0];
    const auto origin = pill->bounds;
    auto begin = [&](int x) {
        std::string response;
        const nlohmann::json request{{"id", "drag"}, {"method", "shell.beginPillDrag"},
                                     {"params", {{"x", x}, {"y", 25}}}};
        pill->webView.rpcHandler(request.dump(), [&](const std::string& r) { response = r; });
        return nlohmann::json::parse(response);
    };
    EXPECT_EQ(begin(-1)["ok"], false);
    EXPECT_FALSE(pill->dragBy);
    const auto result = begin(74);
    ASSERT_EQ(result["ok"], true);
    ASSERT_EQ(result["data"]["captured"], true);
    ASSERT_TRUE(pill->dragBy);
    pill->dragBy(0, 380);
    EXPECT_EQ(pill->bounds.x, origin.x);
    EXPECT_EQ(pill->bounds.y, origin.y + 380);
    pill->dragBy(-320, -85);
    EXPECT_EQ(pill->bounds.x, origin.x - 320);
    EXPECT_EQ(pill->bounds.y, origin.y + 295);
    EXPECT_FALSE(windows->created[1]->visible);
    ASSERT_TRUE(shell->setCardVisible(true));
    pill->dragBy(110, 2000);
    EXPECT_EQ(pill->bounds.bottom(), screen->workArea.bottom() - 4);
    EXPECT_EQ(windows->created[1]->bounds.bottom(), pill->bounds.y - 4);
    ASSERT_EQ(scheduler->timers.size(), 1U);
    shell->shutdown(); // Even exiting within the debounce interval must retain the new position.
    const auto restored = ShellGeometry::computePillBounds(
        screen->workArea, store->prefs.pillOffsetRight, store->prefs.pillOffsetTop);
    EXPECT_EQ(restored.x, pill->bounds.x);
    EXPECT_EQ(restored.y, pill->bounds.y);
}

TEST(ShellCoordinatorTest,
     SerializesSnapshotOrderIgnoresStaleBackgroundEventAndWakesFromTrayOnRollover) {
    auto dailySvc = std::make_shared<MockDailyCardService>();
    auto settingsSvc = std::make_shared<MockSettingsService>();
    auto promptSvc = std::make_shared<MockPromptService>();
    auto histSvc = std::make_shared<MockHistoryService>();
    auto prefsStore = std::make_shared<FakePrefsStore>();
    auto winMgr = std::make_shared<FakeWindowManager>();
    auto tray = std::make_shared<FakeSystemTray>();
    auto screen = std::make_shared<FakeScreenMetrics>();
    auto mainDisp = std::make_shared<FakeMainDispatcher>();
    auto sched = std::make_shared<FakeScheduler>();

    EXPECT_CALL(*dailySvc, getSnapshot())
        .WillOnce(Return(makeSampleDomainSnapshot(1, false)));
    EXPECT_CALL(*dailySvc, subscribeEvents(_)).Times(1);

    auto coord = std::make_shared<ShellCoordinator>(dailySvc,
                                                    settingsSvc,
                                                    promptSvc,
                                                    histSvc,
                                                    prefsStore,
                                                    winMgr,
                                                    tray,
                                                    screen,
                                                    mainDisp,
                                                    sched);
    ASSERT_TRUE(coord->start().has_value());
    ASSERT_EQ(winMgr->created.size(), 2U); // Pill + prewarmed hidden Card
    auto pillRec = winMgr->created[0];
    auto cardRec = winMgr->created[1];
    EXPECT_TRUE(pillRec->visible);
    EXPECT_FALSE(cardRec->visible);

    // 1. Open card via RPC on Pill WebView
    std::string toggleResp;
    pillRec->webView.rpcHandler(
        R"({"id":"req-1","method":"shell.toggleCard","params":{}})",
        [&toggleResp](const std::string& r) { toggleResp = r; });
    const auto toggleJson = nlohmann::json::parse(toggleResp);
    ASSERT_TRUE(toggleJson["ok"].get<bool>());
    EXPECT_TRUE(cardRec->visible);
    const auto verAfterOpen = toggleJson["data"]["stateVersion"].get<std::uint64_t>();

    // 2. Queue a STALE background domain event (domainRevision = 1, unchecked) BEFORE draining main
    coord->onDomainSnapshotUpdated(makeSampleDomainSnapshot(1, false));

    // 3. Synchronously execute card.checkInAndClose via RPC (domainRevision = 2, checkedIn = true)
    EXPECT_CALL(*dailySvc, consumeCardWithCheckIn("seed-g1-1"))
        .WillOnce(Return(makeSampleDomainSnapshot(2, true)));
    std::string checkInResp;
    cardRec->webView.rpcHandler(
        R"({"id":"req-2","method":"card.checkInAndClose","params":{"cardId":"seed-g1-1"}})",
        [&checkInResp](const std::string& r) { checkInResp = r; });

    const auto checkInJson = nlohmann::json::parse(checkInResp);
    ASSERT_TRUE(checkInJson["ok"].get<bool>());
    EXPECT_TRUE(checkInJson["data"]["checkedInToday"].get<bool>());
    EXPECT_FALSE(checkInJson["data"]["cardVisible"].get<bool>());
    EXPECT_FALSE(cardRec->visible);
    EXPECT_EQ(tray->iconState, pal::TrayIconState::CheckedIn);
    const auto verAfterCheckIn = checkInJson["data"]["stateVersion"].get<std::uint64_t>();
    EXPECT_GT(verAfterCheckIn, verAfterOpen);

    // 4. Now drain the delayed stale background event on main thread:
    //    MUST NOT revert checkedInToday or reopen cardRec!
    mainDisp->drainMain();
    auto stateNow = coord->getShellState();
    ASSERT_TRUE(stateNow.has_value());
    EXPECT_TRUE(stateNow->domain.checkedInToday);
    EXPECT_FALSE(stateNow->cardVisible);
    EXPECT_FALSE(cardRec->visible);
    EXPECT_EQ(tray->iconState, pal::TrayIconState::CheckedIn);

    // 5. Native close hides the card or minimizes the pill, without losing the tray callback.
    ASSERT_TRUE(cardRec->onCloseRequested);
    ASSERT_TRUE(pillRec->onCloseRequested);
    coord->activatePrimaryView();
    EXPECT_TRUE(cardRec->onCloseRequested());
    EXPECT_FALSE(cardRec->visible);
    EXPECT_TRUE(pillRec->visible);
    EXPECT_TRUE(pillRec->onCloseRequested());
    EXPECT_FALSE(pillRec->visible);
    EXPECT_TRUE(prefsStore->prefs.minimizedToTray);
    tray->onAction("open_today");
    EXPECT_TRUE(pillRec->visible);
    EXPECT_TRUE(cardRec->visible);
    tray->onAction("toggle_pill");
    EXPECT_FALSE(cardRec->visible);
    EXPECT_FALSE(pillRec->visible);

    // 6. The next cycle restores the pill even when minimized.
    auto rolloverSnap = makeSampleDomainSnapshot(3, false);
    rolloverSnap.cycleId = "2026-11-28";
    coord->onDailyCycleRollover(rolloverSnap);
    mainDisp->drainMain();

    EXPECT_TRUE(pillRec->visible);
    EXPECT_FALSE(prefsStore->prefs.minimizedToTray);
    EXPECT_EQ(tray->iconState, pal::TrayIconState::Unchecked);
}

TEST(ShellCoordinatorTest,
     CancelsInFlightConnectionTestAndDropsLateReplyWhenSettingsWindowClosedOrRecreated) {
    auto dailySvc = std::make_shared<MockDailyCardService>();
    auto settingsSvc = std::make_shared<MockSettingsService>();
    auto promptSvc = std::make_shared<MockPromptService>();
    auto histSvc = std::make_shared<MockHistoryService>();
    auto prefsStore = std::make_shared<FakePrefsStore>();
    auto winMgr = std::make_shared<FakeWindowManager>();
    auto tray = std::make_shared<FakeSystemTray>();
    auto screen = std::make_shared<FakeScreenMetrics>();
    auto mainDisp = std::make_shared<FakeMainDispatcher>();
    auto sched = std::make_shared<FakeScheduler>();

    EXPECT_CALL(*dailySvc, getSnapshot())
        .WillOnce(Return(makeSampleDomainSnapshot(1, false)));
    EXPECT_CALL(*dailySvc, subscribeEvents(_)).Times(1);

    auto coord = std::make_shared<ShellCoordinator>(dailySvc,
                                                    settingsSvc,
                                                    promptSvc,
                                                    histSvc,
                                                    prefsStore,
                                                    winMgr,
                                                    tray,
                                                    screen,
                                                    mainDisp,
                                                    sched);
    ASSERT_TRUE(coord->start().has_value());

    // Open 1st SettingsDialog
    ASSERT_TRUE(coord->openSettingsSurface(domain::SettingsTab::Config).has_value());
    ASSERT_EQ(winMgr->created.size(), 3U);
    auto settingsRec1 = winMgr->created[2];
    EXPECT_EQ(settingsRec1->webView.lastRoute, "#/settings?tab=config");

    int lateReplyInvocations = 0;
    CancelToken capturedSurfaceToken;

    EXPECT_CALL(*settingsSvc, testConnection(_, _))
        .WillOnce(Invoke([&capturedSurfaceToken](const domain::LlmConfig&, const CancelToken& tok)
                             -> Result<domain::ConnectionTestReport> {
            capturedSurfaceToken = tok;
            // Even if testConnection finished just before or during close, return a report:
            return domain::ConnectionTestReport{true, 120, "OK"};
        }));

    settingsRec1->webView.rpcHandler(
        R"({"id":"probe-1","method":"settings.testConnection","params":{"baseUrl":"https://api.anthropic.com","apiKey":"sk-ant-1","model":"claude-sonnet-4-6"}})",
        [&lateReplyInvocations](const std::string&) { ++lateReplyInvocations; });

    ASSERT_EQ(sched->bg.size(), 1U);

    // Run background worker so it queues postToMain callback, THEN close SettingsDialog #1
    // and reopen a brand-new SettingsDialog #2 BEFORE mainDispatcher runs the queued reply!
    sched->drainBg();
    EXPECT_FALSE(capturedSurfaceToken.isCancelled());

    ASSERT_TRUE(settingsRec1->onCloseRequested != nullptr);
    EXPECT_TRUE(settingsRec1->onCloseRequested());
    EXPECT_TRUE(settingsRec1->destroyed);
    // Closing SettingsDialog #1 MUST immediately cancel its surface token!
    EXPECT_TRUE(capturedSurfaceToken.isCancelled());

    // Reopen a new SettingsDialog #2
    ASSERT_TRUE(coord->openSettingsSurface(domain::SettingsTab::Prompt).has_value());
    ASSERT_EQ(winMgr->created.size(), 4U);

    // Drain mainDispatcher: late reply from closed SettingsDialog #1 MUST be dropped!
    mainDisp->drainMain();
    EXPECT_EQ(lateReplyInvocations, 0);
}

TEST(JsonIpcRouterValidationTest, RejectsMalformedJsonAndInvalidParametersCleanly) {
    auto dailySvc = std::make_shared<MockDailyCardService>();
    auto settingsSvc = std::make_shared<MockSettingsService>();
    auto promptSvc = std::make_shared<MockPromptService>();
    auto histSvc = std::make_shared<MockHistoryService>();
    auto prefsStore = std::make_shared<FakePrefsStore>();
    auto winMgr = std::make_shared<FakeWindowManager>();
    auto tray = std::make_shared<FakeSystemTray>();
    auto screen = std::make_shared<FakeScreenMetrics>();
    auto mainDisp = std::make_shared<FakeMainDispatcher>();
    auto sched = std::make_shared<FakeScheduler>();

    EXPECT_CALL(*dailySvc, getSnapshot())
        .WillOnce(Return(makeSampleDomainSnapshot(1, false)));
    EXPECT_CALL(*dailySvc, subscribeEvents(_)).Times(1);

    auto coord = std::make_shared<ShellCoordinator>(dailySvc,
                                                    settingsSvc,
                                                    promptSvc,
                                                    histSvc,
                                                    prefsStore,
                                                    winMgr,
                                                    tray,
                                                    screen,
                                                    mainDisp,
                                                    sched);
    ASSERT_TRUE(coord->start().has_value());
    auto pillRec = winMgr->created[0];

    std::string badJsonResp;
    pillRec->webView.rpcHandler("{not-valid-json", [&badJsonResp](const std::string& r) {
        badJsonResp = r;
    });
    auto j1 = nlohmann::json::parse(badJsonResp);
    EXPECT_FALSE(j1["ok"].get<bool>());
    EXPECT_EQ(j1["error"]["code"], "InvalidArgument");

    std::string emptyCardResp;
    pillRec->webView.rpcHandler(
        R"({"id":"r-empty","method":"card.markKnown","params":{"cardId":"   "}})",
        [&emptyCardResp](const std::string& r) { emptyCardResp = r; });
    auto j2 = nlohmann::json::parse(emptyCardResp);
    EXPECT_EQ(j2["id"], "r-empty");
    EXPECT_FALSE(j2["ok"].get<bool>());
    EXPECT_EQ(j2["error"]["code"], "InvalidArgument");

    // Verify multi-template prompt.* RPC routes and parameter validation
    domain::PromptCatalog sampleCatalog{
        "builtin-practical",
        {
            {"builtin-practical", "工程实战进阶", "实用进阶提示词内容...", true},
            {"custom-1", "自定义实战", "用户新增的提示词内容...", false},
        }};
    EXPECT_CALL(*promptSvc, getCatalog()).WillOnce(Return(sampleCatalog));
    std::string getCatResp;
    pillRec->webView.rpcHandler(
        R"({"id":"p-cat","method":"prompt.getCatalog","params":{}})",
        [&getCatResp](const std::string& r) { getCatResp = r; });
    auto jCat = nlohmann::json::parse(getCatResp);
    ASSERT_TRUE(jCat["ok"].get<bool>());
    EXPECT_EQ(jCat["data"]["activeId"], "builtin-practical");
    ASSERT_EQ(jCat["data"]["templates"].size(), 2U);
    EXPECT_TRUE(jCat["data"]["templates"][0]["isBuiltin"].get<bool>());
    EXPECT_FALSE(jCat["data"]["templates"][1]["isBuiltin"].get<bool>());

    EXPECT_CALL(*promptSvc, createTemplate("新模板", "足够长的提示词内容...", true))
        .WillOnce(Return(sampleCatalog));
    std::string createResp;
    pillRec->webView.rpcHandler(
        R"({"id":"p-new","method":"prompt.create","params":{"name":"新模板","content":"足够长的提示词内容...","setActive":true}})",
        [&createResp](const std::string& r) { createResp = r; });
    EXPECT_TRUE(nlohmann::json::parse(createResp)["ok"].get<bool>());

    std::string badSelectResp;
    pillRec->webView.rpcHandler(
        R"({"id":"p-bad","method":"prompt.select","params":{"id":"   "}})",
        [&badSelectResp](const std::string& r) { badSelectResp = r; });
    EXPECT_FALSE(nlohmann::json::parse(badSelectResp)["ok"].get<bool>());
}

} // namespace dailycard::presentation::testing
