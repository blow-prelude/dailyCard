#include "desktop.hpp"
#include "native.hpp"

#include <shellapi.h>

namespace dailycard::platform::win32 {
namespace {
constexpr UINT trayMessage = WM_APP + 3;
constexpr UINT startCommand = 0x7000;
constexpr wchar_t runKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t runName[] = L"DailyCard";

std::wstring launchCommand() {
    wchar_t path[MAX_PATH]{};
    const auto size = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (!size || size + 2 >= MAX_PATH) return {};
    return L"\"" + std::wstring(path) + L"\"";
}

Result<bool> startsAtLogin(const std::wstring& command) {
    if (command.empty()) {
        return fail(ErrorCode::PlatformError, "SystemTray", "程序路径超出启动项长度限制。");
    }
    wchar_t value[MAX_PATH]{};
    DWORD size = sizeof(value);
    const auto status = RegGetValueW(HKEY_CURRENT_USER, runKey, runName, RRF_RT_REG_SZ,
                                     nullptr, value, &size);
    if (status == ERROR_FILE_NOT_FOUND) return false;
    if (status != ERROR_SUCCESS || command != value) {
        return fail(ErrorCode::PlatformError, "SystemTray",
                    "无法读取启动项或同名项已指向其他程序。", status);
    }
    return true;
}

VoidResult toggleStartup() {
    const auto command = launchCommand();
    auto current = startsAtLogin(command);
    if (!current) return Unexpected(current.error());
    auto status = *current
        ? RegDeleteKeyValueW(HKEY_CURRENT_USER, runKey, runName)
        : RegSetKeyValueW(HKEY_CURRENT_USER, runKey, runName, REG_SZ, command.c_str(),
                           static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
    if (status != ERROR_SUCCESS) {
        return fail(ErrorCode::PlatformError, "SystemTray", "无法修改当前用户的开机启动项。", status);
    }
    return VoidResult::ok();
}

// Render the card and its two status marks using the system's small-icon size.
HICON makeIcon(bool checked) {
    const int size = GetSystemMetrics(SM_CXSMICON);
    const auto dc = CreateCompatibleDC(nullptr);
    const auto screen = GetDC(nullptr);
    const auto color = CreateCompatibleBitmap(screen, size, size);
    ReleaseDC(nullptr, screen);
    const auto mask = CreateBitmap(size, size, 1, 1, nullptr);
    const auto old = SelectObject(dc, mask);
    SelectObject(dc, GetStockObject(NULL_PEN));
    SelectObject(dc, GetStockObject(BLACK_BRUSH));
    PatBlt(dc, 0, 0, size, size, WHITENESS);
    RoundRect(dc, 0, 1, size, size - 1, size / 3, size / 3);
    SelectObject(dc, color);
    PatBlt(dc, 0, 0, size, size, BLACKNESS);
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SetDCBrushColor(dc, RGB(250, 246, 238));
    RoundRect(dc, 0, 1, size, size - 1, size / 3, size / 3);
    if (checked) {
        auto pen = CreatePen(PS_SOLID, size / 7, RGB(58, 125, 92));
        auto previous = SelectObject(dc, pen);
        MoveToEx(dc, size / 4, size / 2, nullptr);
        LineTo(dc, size * 7 / 16, size * 2 / 3);
        LineTo(dc, size * 3 / 4, size / 3);
        SelectObject(dc, previous);
        DeleteObject(pen);
    } else {
        SetDCBrushColor(dc, RGB(217, 130, 43));
        Ellipse(dc, size / 4, size / 4, size * 3 / 4, size * 3 / 4);
    }
    SelectObject(dc, old);
    DeleteDC(dc);
    ICONINFO info{TRUE, 0, 0, mask, color};
    const auto icon = CreateIconIndirect(&info);
    DeleteObject(color);
    DeleteObject(mask);
    return icon;
}
} // namespace

struct SystemTray::Impl {
    NOTIFYICONDATAW icon{};
    HICON pending = makeIcon(false);
    HICON done = makeIcon(true);
    UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    std::vector<pal::TrayMenuItem> items;
    std::function<void(const std::string&)> action;

    ~Impl() {
        if (icon.hWnd) {
            Shell_NotifyIconW(NIM_DELETE, &icon);
            DestroyWindow(icon.hWnd);
        }
        DestroyIcon(pending);
        DestroyIcon(done);
    }

    void showMenu() {
        auto menu = CreatePopupMenu();
        const auto startup = startsAtLogin(launchCommand());
        for (UINT i = 0; i < items.size(); ++i) {
            const auto& item = items[i];
            if (item.id == "quit") {
                AppendMenuW(menu, MF_STRING | (startup && *startup ? MF_CHECKED : 0),
                            startCommand, L"开机自启动（登录时）");
            }
            if (item.isSeparator) {
                AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            } else {
                AppendMenuW(menu, MF_STRING | (item.enabled ? 0 : MF_GRAYED),
                            i + 1, wide(item.label).c_str());
            }
        }
        POINT point{};
        GetCursorPos(&point);
        SetForegroundWindow(icon.hWnd);
        const UINT id = TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD,
                                       point.x, point.y, 0, icon.hWnd, nullptr);
        DestroyMenu(menu);
        PostMessageW(icon.hWnd, WM_NULL, 0, 0);
        if (id == startCommand) {
            auto result = toggleStartup();
            if (!result) reportStartupError(result.error().message);
        } else if (id && id <= items.size() && action) {
            // The callback may replace the entire menu.
            const auto key = items[id - 1].id;
            action(key);
        }
    }

    static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (self && msg == self->taskbarCreated) {
            Shell_NotifyIconW(NIM_ADD, &self->icon);
            return 0;
        }
        if (self && msg == trayMessage) {
            if (lp == WM_LBUTTONUP && self->action) self->action("open_today");
            if (lp == WM_RBUTTONUP) self->showMenu();
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
};

SystemTray::SystemTray() : impl_(std::make_unique<Impl>()) {}
SystemTray::~SystemTray() = default;

VoidResult SystemTray::initialize(pal::TrayIconState initialState, const std::string& tooltip) {
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"DailyCard.Tray";
    wc.lpfnWndProc = Impl::proc;
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return fail(ErrorCode::PlatformError, "SystemTray", "无法注册托盘窗口。", GetLastError());
    }
    auto& icon = impl_->icon;
    icon.cbSize = sizeof(icon);
    icon.hWnd = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP,
                                0, 0, 0, 0, nullptr, nullptr, wc.hInstance, nullptr);
    if (!icon.hWnd) return fail(ErrorCode::PlatformError, "SystemTray", "无法创建托盘窗口。");
    SetWindowLongPtrW(icon.hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(impl_.get()));
    icon.uID = 1;
    icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    icon.uCallbackMessage = trayMessage;
    icon.hIcon = initialState == pal::TrayIconState::CheckedIn ? impl_->done : impl_->pending;
    wcsncpy_s(icon.szTip, wide(tooltip).c_str(), _TRUNCATE);
    if (!Shell_NotifyIconW(NIM_ADD, &icon)) {
        return fail(ErrorCode::PlatformError, "SystemTray", "无法添加 DailyCard 托盘图标。");
    }
    return VoidResult::ok();
}

void SystemTray::setIconState(pal::TrayIconState state) {
    auto next = state == pal::TrayIconState::CheckedIn ? impl_->done : impl_->pending;
    if (impl_->icon.hIcon != next) {
        impl_->icon.hIcon = next;
        Shell_NotifyIconW(NIM_MODIFY, &impl_->icon);
    }
}

void SystemTray::setMenu(const std::vector<pal::TrayMenuItem>& items) { impl_->items = items; }

void SystemTray::setMenuActionCallback(std::function<void(const std::string&)> callback) {
    impl_->action = std::move(callback);
}

} // namespace dailycard::platform::win32
