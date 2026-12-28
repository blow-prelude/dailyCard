#pragma once

#include "dailycard/common/result.hpp"
#include "dailycard/pal/i_screen_metrics.hpp"
#include <functional>
#include <memory>
#include <string>

namespace dailycard::pal {

enum class SurfaceRole {
    FloatingPill,
    CardPopover,
    SettingsDialog
};

struct WindowCreateSpec {
    SurfaceRole role{SurfaceRole::FloatingPill};
    std::string title;
    Rect initialBounds;
    bool resizable{false};
    bool visibleOnCreate{false};
};

class IWebViewHost {
public:
    virtual ~IWebViewHost() = default;
    IWebViewHost(const IWebViewHost&) = delete;
    IWebViewHost& operator=(const IWebViewHost&) = delete;

    virtual VoidResult navigateToRoute(const std::string& hashRoute) = 0;

    // AsyncReplyFn is thread-safe and MUST safely no-op if the owning WebView/surface was destroyed.
    using AsyncReplyFn = std::function<void(const std::string& responseJson)>;
    using RpcRequestHandler =
        std::function<void(const std::string& requestJson, AsyncReplyFn reply)>;
    virtual void bindAsyncRpc(RpcRequestHandler handler) = 0;

    virtual void pushServerEvent(const std::string& eventJson) = 0;

protected:
    IWebViewHost() = default;
};

class IWindowSurface {
public:
    virtual ~IWindowSurface() = default;
    IWindowSurface(const IWindowSurface&) = delete;
    IWindowSurface& operator=(const IWindowSurface&) = delete;

    virtual void show() = 0;
    virtual void hide() = 0;
    virtual void presentAndFocus() = 0;
    virtual bool isVisible() const = 0;

    virtual void setPosition(int x, int y) = 0;
    virtual void moveBy(int dx, int dy) = 0;
    virtual Rect getBounds() const = 0;

    // The grab point is in logical client coordinates. When captured, the surface
    // reports movement until release. Otherwise the web view continues the drag.
    virtual bool beginMouseDrag(int, int, std::function<void(int, int)>) { return false; }

    virtual void setFocusLostCallback(std::function<void()> onFocusLost) = 0;
    virtual void setCloseRequestedCallback(std::function<bool()> onCloseRequested) = 0;

    virtual IWebViewHost& webView() = 0;

protected:
    IWindowSurface() = default;
};

class IWindowManager {
public:
    virtual ~IWindowManager() = default;
    IWindowManager(const IWindowManager&) = delete;
    IWindowManager& operator=(const IWindowManager&) = delete;

    virtual Result<std::unique_ptr<IWindowSurface>> createSurface(const WindowCreateSpec& spec) = 0;

protected:
    IWindowManager() = default;
};

} // namespace dailycard::pal
