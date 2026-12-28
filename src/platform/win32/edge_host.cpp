#include "edge_host.hpp"
#include <shellapi.h>

namespace dailycard::platform::win32 {
using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

namespace {
constexpr wchar_t localPage[] = L"https://dailycard.local/index.html";

bool localDocument(const wchar_t* uri) {
    if (!uri) return false;
    const std::wstring_view url(uri);
    return url.substr(0, url.find(L'#')) == localPage;
}
} // namespace

EdgeHost::EdgeHost(HWND parent, bool transparent, std::filesystem::path webRoot,
                   std::filesystem::path profile, std::shared_ptr<pal::IMainThreadDispatcher> dispatcher,
                   std::shared_ptr<pal::ILogger> logger)
    : parent_(parent), transparent_(transparent), webRoot_(std::move(webRoot)),
      profile_(std::move(profile)), dispatcher_(std::move(dispatcher)), logger_(std::move(logger)) {}

EdgeHost::~EdgeHost() {
    if (controller_) controller_->Close();
}

VoidResult EdgeHost::navigateToRoute(const std::string& route) {
    if (route.rfind("#/", 0) != 0) {
        return fail(ErrorCode::InvalidArgument, "EdgeHost", "无效的本地页面路由。");
    }
    url_ = localPage + wide(route);
    const HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
        nullptr, profile_.c_str(), nullptr,
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            [weak = weak_from_this()](HRESULT status, ICoreWebView2Environment* environment) {
                if (auto self = weak.lock()) {
                    if (SUCCEEDED(status)) status = self->createController(environment);
                    if (FAILED(status)) self->reportError(status);
                }
                return S_OK;
            }).Get());
    if (FAILED(hr)) {
        return fail(ErrorCode::PlatformError, "EdgeHost", "无法启动 WebView2 运行时。", hr);
    }
    return VoidResult::ok();
}

void EdgeHost::bindAsyncRpc(RpcRequestHandler handler) { handler_ = std::move(handler); }

void EdgeHost::pushServerEvent(const std::string& json) {
    // Each document requests a fresh snapshot before rendering its first frame.
    if (ready_) send(json);
}

void EdgeHost::resize() {
    if (!controller_) return;
    RECT bounds{};
    GetClientRect(parent_, &bounds);
    controller_->put_Bounds(bounds);
}

void EdgeHost::moved() {
    if (controller_) controller_->NotifyParentWindowPositionChanged();
}

void EdgeHost::show(bool visible) {
    if (controller_) controller_->put_IsVisible(visible);
}

void EdgeHost::focus() {
    if (controller_) controller_->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
}

HRESULT EdgeHost::createController(ICoreWebView2Environment* environment) {
    ComPtr<ICoreWebView2Environment7> v7;
    HRESULT hr = environment->QueryInterface(IID_PPV_ARGS(&v7));
    if (FAILED(hr)) return hr;
    LPWSTR folder = nullptr;
    hr = v7->get_UserDataFolder(&folder);
    if (FAILED(hr)) return hr;
    std::error_code ec;
    const bool local = std::filesystem::equivalent(folder, profile_, ec);
    CoTaskMemFree(folder);
    if (!local) return E_ACCESSDENIED;

    return environment->CreateCoreWebView2Controller(
        parent_, Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
            [weak = weak_from_this()](HRESULT status, ICoreWebView2Controller* controller) {
                if (auto self = weak.lock()) {
                    if (SUCCEEDED(status)) status = self->attach(controller);
                    if (FAILED(status)) self->reportError(status);
                } else if (controller) {
                    controller->Close();
                }
                return S_OK;
            }).Get());
}

HRESULT EdgeHost::attach(ICoreWebView2Controller* controller) {
    controller_ = controller;
    HRESULT hr = controller_->get_CoreWebView2(&view_);
    if (FAILED(hr)) return hr;
    if (transparent_) {
        ComPtr<ICoreWebView2Controller2> v2;
        if (FAILED(hr = controller_.As(&v2))) return hr;
        if (FAILED(hr = v2->put_DefaultBackgroundColor({0, 0, 0, 0}))) return hr;
    }
    resize();
    show(IsWindowVisible(parent_) != FALSE);

    ComPtr<ICoreWebView2Settings> settings;
    if (FAILED(hr = view_->get_Settings(&settings))) return hr;
    settings->put_AreDevToolsEnabled(FALSE);
    settings->put_AreDefaultContextMenusEnabled(FALSE);
    settings->put_IsZoomControlEnabled(FALSE);
    settings->put_AreHostObjectsAllowed(FALSE);
    ComPtr<ICoreWebView2Settings3> keys;
    if (SUCCEEDED(settings.As(&keys))) keys->put_AreBrowserAcceleratorKeysEnabled(FALSE);
    ComPtr<ICoreWebView2Settings4> form;
    if (SUCCEEDED(settings.As(&form))) {
        form->put_IsPasswordAutosaveEnabled(FALSE);
        form->put_IsGeneralAutofillEnabled(FALSE);
    }

    ComPtr<ICoreWebView2_3> v3;
    if (FAILED(hr = view_.As(&v3))) return hr;
    hr = v3->SetVirtualHostNameToFolderMapping(
        L"dailycard.local", webRoot_.c_str(), COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY);
    if (FAILED(hr)) return hr;
    if (FAILED(hr = bindEvents())) return hr;
    return view_->Navigate(url_.c_str());
}

HRESULT EdgeHost::bindEvents() {
    EventRegistrationToken token{};
    HRESULT hr = view_->add_NavigationStarting(
        Callback<ICoreWebView2NavigationStartingEventHandler>(
            [](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) {
                LPWSTR uri = nullptr;
                args->get_Uri(&uri);
                args->put_Cancel(!localDocument(uri));
                CoTaskMemFree(uri);
                return S_OK;
            }).Get(), &token);
    if (FAILED(hr)) return hr;
    hr = view_->add_NewWindowRequested(
        Callback<ICoreWebView2NewWindowRequestedEventHandler>(
            [](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) {
                args->put_Handled(TRUE);
                LPWSTR uri = nullptr;
                BOOL user = FALSE;
                args->get_IsUserInitiated(&user);
                if (user && SUCCEEDED(args->get_Uri(&uri)) && uri &&
                    (wcsncmp(uri, L"https://", 8) == 0 || wcsncmp(uri, L"http://", 7) == 0)) {
                    ShellExecuteW(nullptr, L"open", uri, nullptr, nullptr, SW_SHOWNORMAL);
                }
                CoTaskMemFree(uri);
                return S_OK;
            }).Get(), &token);
    if (FAILED(hr)) return hr;
    hr = view_->add_NavigationCompleted(
        Callback<ICoreWebView2NavigationCompletedEventHandler>(
            [weak = weak_from_this()](ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs* args) {
                BOOL success = FALSE;
                args->get_IsSuccess(&success);
                if (auto self = weak.lock()) {
                    if (!success) self->reportError(E_FAIL);
                    else if (GetForegroundWindow() == self->parent_) self->focus();
                }
                return S_OK;
            }).Get(), &token);
    if (FAILED(hr)) return hr;
    return view_->add_WebMessageReceived(
        Callback<ICoreWebView2WebMessageReceivedEventHandler>(
            [weak = weak_from_this()](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) {
                if (auto self = weak.lock()) self->receive(args);
                return S_OK;
            }).Get(), &token);
}

void EdgeHost::receive(ICoreWebView2WebMessageReceivedEventArgs* args) {
    LPWSTR source = nullptr;
    LPWSTR payload = nullptr;
    args->get_Source(&source);
    if (localDocument(source) && SUCCEEDED(args->TryGetWebMessageAsString(&payload))) {
        if (!ready_) logger_->log(pal::LogLevel::Info, "WebView2", "IPC ready " + utf8(url_));
        ready_ = true;
        handler_(utf8(payload), [weak = weak_from_this(), dispatcher = dispatcher_](const std::string& json) {
            dispatcher->postToMain([weak, json]() {
                if (auto self = weak.lock()) self->send(json);
            });
        });
    }
    CoTaskMemFree(payload);
    CoTaskMemFree(source);
}

void EdgeHost::send(const std::string& json) {
    if (FAILED(view_->PostWebMessageAsJson(wide(json).c_str()))) {
        logger_->log(pal::LogLevel::Error, "WebView2", "Failed to deliver IPC response");
    }
}

void EdgeHost::reportError(HRESULT hr) {
    const auto message = "WebView2 无法加载本地页面，错误码 " + std::to_string(hr);
    logger_->log(pal::LogLevel::Error, "WebView2", message);
    // Avoid nested message loops inside WebView2 callbacks.
    dispatcher_->postToMain([message]() {
        reportStartupError(message);
        PostQuitMessage(1);
    });
}

} // namespace dailycard::platform::win32
