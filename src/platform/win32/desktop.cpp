#include "desktop.hpp"
#include "native.hpp"

#include <objbase.h>
#include <deque>
#include <mutex>

namespace dailycard::platform::win32 {
namespace {
constexpr UINT dispatchMessage = WM_APP + 1;
constexpr UINT activateMessage = WM_APP + 2;
constexpr wchar_t dispatchClass[] = L"DailyCard.Dispatcher";

pal::Rect workArea(HMONITOR monitor) {
    MONITORINFO info{sizeof(info)};
    GetMonitorInfoW(monitor, &info);
    const auto& r = info.rcWork;
    const int dpi = GetDpiForSystem();
    return {MulDiv(r.left, 96, dpi), MulDiv(r.top, 96, dpi),
            MulDiv(r.right - r.left, 96, dpi), MulDiv(r.bottom - r.top, 96, dpi)};
}
} // namespace

struct ApplicationLoop::Impl {
    DWORD thread = GetCurrentThreadId();
    HWND window{};
    HANDLE instance{};
    bool comInitialized{};
    std::mutex mutex;
    std::deque<std::function<void()>> tasks;
    std::function<void()> activate;
    std::function<void()> shutdown;

    static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_NCCREATE) {
            const auto args = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(args->lpCreateParams));
        }
        auto self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
        switch (msg) {
        case dispatchMessage: {
            std::deque<std::function<void()>> tasks;
            {
                std::lock_guard<std::mutex> lock(self->mutex);
                tasks.swap(self->tasks);
            }
            for (auto& task : tasks) task();
            return 0;
        }
        case activateMessage:
            if (self->activate) self->activate();
            return 0;
        case WM_ENDSESSION:
            if (wp) {
                if (self->shutdown) self->shutdown();
                PostQuitMessage(0);
            }
            return 0;
        case WM_CLOSE:
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
        }
    }
};

ApplicationLoop::ApplicationLoop() : impl_(std::make_unique<Impl>()) {}

ApplicationLoop::~ApplicationLoop() {
    if (impl_->window) DestroyWindow(impl_->window);
    if (impl_->instance) CloseHandle(impl_->instance);
    if (impl_->comInitialized) CoUninitialize();
}

VoidResult ApplicationLoop::initialize(int&, char**&) {
    // Keep one consistent scale for screen bounds, CSS coordinates and drag deltas.
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);
    const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(hr)) return fail(ErrorCode::PlatformError, "ApplicationLoop", "COM 初始化失败。", hr);
    impl_->comInitialized = true;
    return VoidResult::ok();
}

Result<bool> ApplicationLoop::tryAcquirePrimaryInstance() {
    impl_->instance = CreateMutexW(nullptr, FALSE, L"Local\\DailyCard.Desktop");
    const auto status = GetLastError();
    if (!impl_->instance) {
        return fail(ErrorCode::PlatformError, "ApplicationLoop", "无法创建单实例锁。", status);
    }
    if (status == ERROR_ALREADY_EXISTS) {
        // The first process may still be creating its dispatch window.
        for (int i = 0; i < 50; ++i) {
            if (auto window = FindWindowW(dispatchClass, nullptr)) {
                DWORD pid = 0;
                GetWindowThreadProcessId(window, &pid);
                AllowSetForegroundWindow(pid);
                if (PostMessageW(window, activateMessage, 0, 0)) return false;
                break;
            }
            Sleep(20);
        }
        return fail(ErrorCode::PlatformError, "ApplicationLoop", "无法唤醒已运行的 DailyCard。");
    }
    WNDCLASSW wc{};
    wc.lpfnWndProc = Impl::proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = dispatchClass;
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return fail(ErrorCode::PlatformError, "ApplicationLoop", "无法注册消息窗口。", GetLastError());
    }
    impl_->window = CreateWindowExW(WS_EX_TOOLWINDOW, dispatchClass, L"", WS_POPUP,
                                    0, 0, 0, 0, nullptr, nullptr, wc.hInstance, impl_.get());
    if (!impl_->window) {
        return fail(ErrorCode::PlatformError, "ApplicationLoop", "无法创建消息窗口。", GetLastError());
    }
    return true;
}

void ApplicationLoop::postToMain(std::function<void()> task) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->tasks.push_back(std::move(task));
    if (impl_->tasks.size() == 1) PostMessageW(impl_->window, dispatchMessage, 0, 0);
}

bool ApplicationLoop::isMainThread() const noexcept {
    return GetCurrentThreadId() == impl_->thread;
}

void ApplicationLoop::setSecondaryLaunchCallback(std::function<void()> callback) {
    impl_->activate = std::move(callback);
}

void ApplicationLoop::setShutdownSignalHandler(std::function<void()> callback) {
    impl_->shutdown = std::move(callback);
}

int ApplicationLoop::run() {
    MSG msg{};
    int result;
    while ((result = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return result < 0 ? 1 : static_cast<int>(msg.wParam);
}

void ApplicationLoop::quit() {
    PostMessageW(impl_->window, WM_CLOSE, 0, 0);
}

pal::Rect ScreenMetrics::getPrimaryWorkArea() const {
    return workArea(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY));
}

pal::Rect ScreenMetrics::getWorkAreaAtPoint(int x, int y) const {
    const int dpi = GetDpiForSystem();
    return workArea(MonitorFromPoint({MulDiv(x, dpi, 96), MulDiv(y, dpi, 96)},
                                     MONITOR_DEFAULTTONEAREST));
}

double ScreenMetrics::getScaleFactor() const { return GetDpiForSystem() / 96.0; }

} // namespace dailycard::platform::win32
