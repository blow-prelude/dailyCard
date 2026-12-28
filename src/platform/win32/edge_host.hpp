#pragma once

#include "desktop.hpp"
#include "native.hpp"
#include <wrl.h>
#include <WebView2.h>

namespace dailycard::platform::win32 {

// Only the surface owns this host. All asynchronous callbacks use weak references.
class EdgeHost final : public pal::IWebViewHost, public std::enable_shared_from_this<EdgeHost> {
public:
    EdgeHost(HWND parent, bool transparent, std::filesystem::path webRoot,
             std::filesystem::path profile, std::shared_ptr<pal::IMainThreadDispatcher> dispatcher,
             std::shared_ptr<pal::ILogger> logger);
    ~EdgeHost() override;

    VoidResult navigateToRoute(const std::string& route) override;
    void bindAsyncRpc(RpcRequestHandler handler) override;
    void pushServerEvent(const std::string& json) override;

    void resize();
    void moved();
    void show(bool visible);
    void focus();

private:
    HRESULT createController(ICoreWebView2Environment* environment);
    HRESULT attach(ICoreWebView2Controller* controller);
    HRESULT bindEvents();
    void receive(ICoreWebView2WebMessageReceivedEventArgs* args);
    void send(const std::string& json);
    void reportError(HRESULT hr);

    HWND parent_;
    bool transparent_;
    std::filesystem::path webRoot_;
    std::filesystem::path profile_;
    std::shared_ptr<pal::IMainThreadDispatcher> dispatcher_;
    std::shared_ptr<pal::ILogger> logger_;
    RpcRequestHandler handler_;
    Microsoft::WRL::ComPtr<ICoreWebView2Controller> controller_;
    Microsoft::WRL::ComPtr<ICoreWebView2> view_;
    std::wstring url_;
    bool ready_{false};
};

} // namespace dailycard::platform::win32
