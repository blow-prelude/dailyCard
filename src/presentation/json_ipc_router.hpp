#pragma once

#include "dailycard/common/cancel_token.hpp"
#include "dailycard/domain/services.hpp"
#include "dailycard/pal/i_application_loop.hpp"
#include "dailycard/pal/i_task_scheduler.hpp"
#include "dailycard/pal/i_window_system.hpp"
#include "dailycard/presentation/i_shell_controller.hpp"
#include <atomic>
#include <functional>
#include <memory>
#include <string>

namespace dailycard::presentation {

struct SurfaceRpcSession {
    CancelSource cancelSource;
    std::atomic<bool> alive{true};

    void close() noexcept {
        alive.store(false, std::memory_order_release);
        cancelSource.cancel();
    }
};

class JsonIpcRouter {
public:
    using SessionActiveCheck = std::function<bool(const SurfaceRpcSession* session)>;

    JsonIpcRouter(IShellController& shellController,
                  std::shared_ptr<domain::IDailyCardService> dailyCardService,
                  std::shared_ptr<domain::ISettingsService> settingsService,
                  std::shared_ptr<domain::IPromptService> promptService,
                  std::shared_ptr<domain::IHistoryService> historyService,
                  std::shared_ptr<pal::ITaskScheduler> scheduler,
                  std::shared_ptr<pal::IMainThreadDispatcher> mainDispatcher,
                  CancelToken appCancelToken = {},
                  SessionActiveCheck sessionActiveCheck = {});

    void handleRpc(const std::string& rawRequestJson,
                   std::shared_ptr<const SurfaceRpcSession> session,
                   pal::IWebViewHost::AsyncReplyFn reply);

private:
    IShellController& shellController_;
    std::shared_ptr<domain::IDailyCardService> dailyCardService_;
    std::shared_ptr<domain::ISettingsService> settingsService_;
    std::shared_ptr<domain::IPromptService> promptService_;
    std::shared_ptr<domain::IHistoryService> historyService_;
    std::shared_ptr<pal::ITaskScheduler> scheduler_;
    std::shared_ptr<pal::IMainThreadDispatcher> mainDispatcher_;
    CancelToken appCancelToken_;
    SessionActiveCheck sessionActiveCheck_;
};

} // namespace dailycard::presentation
