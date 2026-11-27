#pragma once

#include "dailycard/pal/i_application_loop.hpp"
#include "dailycard/pal/i_logger.hpp"
#include "dailycard/pal/i_window_system.hpp"
#include <filesystem>
#include <memory>

typedef struct _GtkWidget GtkWidget;

namespace dailycard::platform::linux_x11 {

class WebKitGtkWebViewHost final : public pal::IWebViewHost {
public:
    WebKitGtkWebViewHost(const std::filesystem::path& webUiDistDir,
                         bool transparentBackground,
                         bool suppressDefaultContextMenu,
                         std::shared_ptr<pal::IMainThreadDispatcher> mainDispatcher,
                         std::shared_ptr<pal::ILogger> logger = nullptr);
    ~WebKitGtkWebViewHost() override;

    GtkWidget* widget() const noexcept;

    VoidResult navigateToRoute(const std::string& hashRoute) override;
    void bindAsyncRpc(RpcRequestHandler handler) override;
    void pushServerEvent(const std::string& eventJson) override;

private:
    struct State;
    std::shared_ptr<State> state_;
};

} // namespace dailycard::platform::linux_x11
