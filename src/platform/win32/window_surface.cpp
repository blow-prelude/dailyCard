#include "edge_host.hpp"
#include <dwmapi.h>

namespace dailycard::platform::win32 {
namespace {
int pixels(int logical) { return MulDiv(logical, GetDpiForSystem(), 96); }

class WindowSurface final : public pal::IWindowSurface {
public:
    ~WindowSurface() override {
        if (!window_) return;
        endDrag();
        SetWindowLongPtrW(window_, GWLP_USERDATA, 0);
        host_.reset();
        DestroyWindow(window_);
    }

    VoidResult create(const pal::WindowCreateSpec& spec, const std::filesystem::path& webRoot,
                      const std::filesystem::path& profile,
                      std::shared_ptr<pal::IMainThreadDispatcher> dispatcher,
                      std::shared_ptr<pal::ILogger> logger) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"DailyCard.Surface";
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            return fail(ErrorCode::PlatformError, "WindowSurface", "无法注册桌面窗口。", GetLastError());
        }

        bounds_ = spec.initialBounds;
        const bool floating = spec.role != pal::SurfaceRole::SettingsDialog;
        const DWORD style = floating ? WS_POPUP : WS_OVERLAPPEDWINDOW;
        const DWORD extended = floating ? WS_EX_TOOLWINDOW | WS_EX_TOPMOST : WS_EX_APPWINDOW;
        RECT rect{0, 0, pixels(bounds_.width), pixels(bounds_.height)};
        AdjustWindowRectEx(&rect, style, FALSE, extended);
        window_ = CreateWindowExW(extended, wc.lpszClassName, wide(spec.title).c_str(),
                                  style | WS_CLIPCHILDREN, pixels(bounds_.x) + rect.left,
                                  pixels(bounds_.y) + rect.top, rect.right - rect.left,
                                  rect.bottom - rect.top, nullptr, nullptr, wc.hInstance, nullptr);
        if (!window_) {
            return fail(ErrorCode::PlatformError, "WindowSurface", "无法创建桌面窗口。", GetLastError());
        }
        if (floating) {
            MARGINS margins{-1, -1, -1, -1};
            DwmExtendFrameIntoClientArea(window_, &margins);
        }
        host_ = std::make_shared<EdgeHost>(window_, floating, webRoot, profile,
                                           std::move(dispatcher), std::move(logger));
        SetWindowLongPtrW(window_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        if (spec.visibleOnCreate) show();
        return VoidResult::ok();
    }

    void show() override {
        ShowWindow(window_, SW_SHOWNOACTIVATE);
        host_->show(true);
    }

    void hide() override {
        endDrag();
        ShowWindow(window_, SW_HIDE);
        host_->show(false);
    }

    void presentAndFocus() override {
        ShowWindow(window_, IsIconic(window_) ? SW_RESTORE : SW_SHOW);
        host_->show(true);
        SetForegroundWindow(window_);
        host_->focus();
    }

    bool isVisible() const override { return IsWindowVisible(window_) != FALSE; }

    void setPosition(int x, int y) override {
        bounds_.x = x;
        bounds_.y = y;
        SetWindowPos(window_, nullptr, pixels(x), pixels(y), 0, 0,
                     SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOSIZE);
    }

    void moveBy(int dx, int dy) override { setPosition(bounds_.x + dx, bounds_.y + dy); }
    pal::Rect getBounds() const override { return bounds_; }
    bool beginMouseDrag(int x, int y, std::function<void(int, int)> dragBy) override {
        // A short flick may already have ended by the time WebView2 delivers the request.
        const int primary = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
        if (!(GetAsyncKeyState(primary) & 0x8000)) return false;
        SetCapture(window_);
        if (GetCapture() != window_) return false;
        grab_ = {x, y};
        dragBy_ = std::move(dragBy);
        SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
        followCursor();
        return true;
    }
    pal::IWebViewHost& webView() override { return *host_; }
    void setFocusLostCallback(std::function<void()> fn) override { focusLost_ = std::move(fn); }
    void setCloseRequestedCallback(std::function<bool()> fn) override { close_ = std::move(fn); }

private:
    void followCursor() {
        // Anchor to the original press, independent of WebView frame rate and
        // the window's changing client origin. Convert once, not per delta.
        POINT pt{};
        if (!GetCursorPos(&pt)) return;
        const auto dpi = GetDpiForSystem();
        const int dx = MulDiv(pt.x, 96, dpi) - grab_.x - bounds_.x;
        const int dy = MulDiv(pt.y, 96, dpi) - grab_.y - bounds_.y;
        if (dx || dy) dragBy_(dx, dy);
    }

    void endDrag() {
        dragBy_ = {};
        if (GetCapture() == window_) ReleaseCapture();
    }

    static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto self = reinterpret_cast<WindowSurface*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
        switch (msg) {
        case WM_MOUSEMOVE:
            if (self->dragBy_) {
                if (wp & MK_LBUTTON) self->followCursor();
                else self->endDrag();
                return 0;
            }
            break;
        case WM_LBUTTONUP:
            if (self->dragBy_) {
                self->followCursor();
                self->endDrag();
                return 0;
            }
            break;
        case WM_CANCELMODE:
            self->endDrag();
            break;
        case WM_CAPTURECHANGED:
            self->dragBy_ = {};
            break;
        case WM_SIZE:
            self->host_->resize();
            self->host_->show(wp != SIZE_MINIMIZED && IsWindowVisible(hwnd));
            break;
        case WM_MOVE:
            self->host_->moved();
            break;
        case WM_SETFOCUS:
            self->host_->focus();
            break;
        case WM_ACTIVATE:
            // Defer blur so clicking the pill can toggle a visible card exactly once.
            if (LOWORD(wp) == WA_INACTIVE && self->focusLost_) SetTimer(hwnd, 1, 120, nullptr);
            else KillTimer(hwnd, 1);
            break;
        case WM_TIMER:
            if (wp == 1) {
                KillTimer(hwnd, 1);
                if (IsWindowVisible(hwnd) && GetForegroundWindow() != hwnd && self->focusLost_) {
                    self->focusLost_();
                }
            }
            break;
        case WM_CLOSE: {
            // Closing settings may destroy this surface synchronously.
            const auto callback = self->close_;
            if (!callback || !callback()) ShowWindow(hwnd, SW_HIDE);
            return 0;
        }
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    HWND window_{};
    POINT grab_{};
    std::function<void(int, int)> dragBy_;
    pal::Rect bounds_;
    std::shared_ptr<EdgeHost> host_;
    std::function<void()> focusLost_;
    std::function<bool()> close_;
};
} // namespace

WindowManager::WindowManager(std::filesystem::path webRoot, std::filesystem::path profile,
                             std::shared_ptr<pal::IMainThreadDispatcher> dispatcher,
                             std::shared_ptr<pal::ILogger> logger)
    : webRoot_(std::move(webRoot)), profile_(std::move(profile)),
      dispatcher_(std::move(dispatcher)), logger_(std::move(logger)) {}

Result<std::unique_ptr<pal::IWindowSurface>> WindowManager::createSurface(
    const pal::WindowCreateSpec& spec) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(webRoot_ / "index.html", ec)) {
        return fail(ErrorCode::PlatformError, "WindowManager",
                    "找不到 web-ui/dist/index.html，请先运行 Windows 构建脚本。");
    }
    auto surface = std::make_unique<WindowSurface>();
    auto result = surface->create(spec, webRoot_, profile_, dispatcher_, logger_);
    if (!result) return Unexpected(result.error());
    return std::unique_ptr<pal::IWindowSurface>(std::move(surface));
}

} // namespace dailycard::platform::win32
