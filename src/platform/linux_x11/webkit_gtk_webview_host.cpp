#include "platform/linux_x11/webkit_gtk_webview_host.hpp"

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <gio/gio.h>
#include <gtk/gtk.h>
#include <mutex>
#include <nlohmann/json.hpp>
#include <string>
#include <webkit2/webkit2.h>

namespace dailycard::platform::linux_x11 {

namespace {

constexpr const char* kBridgeBootstrapScript = R"JS(
(() => {
  if (typeof window.dailycard_invoke === 'function') return;
  const pending = new Map();
  let nextSeq = 1;

  window.__dailycard_rpc_resolve = (seq, rawRespJson) => {
    const item = pending.get(seq);
    if (!item) return;
    pending.delete(seq);
    item.resolve(rawRespJson);
  };

  window.__dailycard_dispatch_event = (rawEventJson) => {
    if (typeof window.__dailycard_on_event === 'function') {
      window.__dailycard_on_event(rawEventJson);
    }
  };

  window.dailycard_invoke = (reqJson) => new Promise((resolve, reject) => {
    const seq = nextSeq++;
    pending.set(seq, { resolve, reject });
    try {
      window.webkit.messageHandlers.dailycard_invoke.postMessage(
        JSON.stringify({ seq, payload: String(reqJson) })
      );
    } catch (err) {
      pending.delete(seq);
      reject(err);
    }
  });
})();
)JS";

const char* guessMimeType(const std::filesystem::path& filePath) noexcept {
    const auto ext = filePath.extension().string();
    if (ext == ".html" || ext == ".htm") return "text/html; charset=utf-8";
    if (ext == ".js" || ext == ".mjs") return "text/javascript; charset=utf-8";
    if (ext == ".css") return "text/css; charset=utf-8";
    if (ext == ".svg") return "image/svg+xml";
    if (ext == ".json") return "application/json; charset=utf-8";
    if (ext == ".png") return "image/png";
    if (ext == ".woff2") return "font/woff2";
    if (ext == ".ico") return "image/x-icon";
    return "application/octet-stream";
}

struct SharedSchemeContext {
    std::filesystem::path canonicalRoot;
    WebKitWebContext* webContext{nullptr};
};

void handleDailyCardUriScheme(WebKitURISchemeRequest* request, gpointer userData) {
    auto* ctx = static_cast<SharedSchemeContext*>(userData);
    const char* rawPath = webkit_uri_scheme_request_get_path(request);
    std::string relPath = (rawPath != nullptr) ? rawPath : "";
    while (!relPath.empty() && relPath.front() == '/') {
        relPath.erase(relPath.begin());
    }
    if (relPath.empty()) {
        relPath = "index.html";
    }

    std::error_code ec;
    const auto target = std::filesystem::weakly_canonical(ctx->canonicalRoot / relPath, ec);
    const std::string rootPrefix = ctx->canonicalRoot.string();
    const std::string targetStr = target.string();

    if (ec || targetStr.rfind(rootPrefix, 0) != 0 ||
        !std::filesystem::is_regular_file(target, ec)) {
        GError* err = g_error_new_literal(
            G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "Requested dailycard:// asset not found");
        webkit_uri_scheme_request_finish_error(request, err);
        g_error_free(err);
        return;
    }

    std::ifstream in(target, std::ios::in | std::ios::binary | std::ios::ate);
    if (!in.is_open()) {
        GError* err = g_error_new_literal(
            G_IO_ERROR, G_IO_ERROR_FAILED, "Failed opening dailycard:// asset");
        webkit_uri_scheme_request_finish_error(request, err);
        g_error_free(err);
        return;
    }

    const auto fileSize = static_cast<std::size_t>(in.tellg());
    in.seekg(0, std::ios::beg);

    gpointer buf = fileSize > 0 ? g_malloc(fileSize) : g_malloc(1);
    if (fileSize > 0) {
        in.read(static_cast<char*>(buf), static_cast<std::streamsize>(fileSize));
    }

    GInputStream* stream = g_memory_input_stream_new_from_data(
        buf, static_cast<gssize>(fileSize), g_free);

    WebKitURISchemeResponse* response =
        webkit_uri_scheme_response_new(stream, static_cast<gint64>(fileSize));
    webkit_uri_scheme_response_set_status(response, 200, "OK");
    webkit_uri_scheme_response_set_content_type(response, guessMimeType(target));

    SoupMessageHeaders* hdrs = soup_message_headers_new(SOUP_MESSAGE_HEADERS_RESPONSE);
    soup_message_headers_append(hdrs, "Access-Control-Allow-Origin", "*");
    soup_message_headers_append(hdrs, "Cache-Control", "no-store");
    // Note: webkit_uri_scheme_response_set_http_headers is transfer-full on hdrs.
    webkit_uri_scheme_response_set_http_headers(response, hdrs);

    webkit_uri_scheme_request_finish_with_response(request, response);
    g_object_unref(response);
    g_object_unref(stream);
}

WebKitWebContext* ensureSharedWebContext(const std::filesystem::path& webUiDistDir) {
    static std::once_flag onceFlag;
    static SharedSchemeContext shared;

    std::call_once(onceFlag, [&webUiDistDir]() {
        std::error_code ec;
        shared.canonicalRoot = std::filesystem::weakly_canonical(webUiDistDir, ec);
        if (ec) {
            shared.canonicalRoot = webUiDistDir;
        }
        shared.webContext = webkit_web_context_get_default();
        WebKitSecurityManager* sec = webkit_web_context_get_security_manager(shared.webContext);
        webkit_security_manager_register_uri_scheme_as_secure(sec, "dailycard");
        webkit_security_manager_register_uri_scheme_as_cors_enabled(sec, "dailycard");
        webkit_security_manager_register_uri_scheme_as_local(sec, "dailycard");

        webkit_web_context_register_uri_scheme(shared.webContext,
                                               "dailycard",
                                               &handleDailyCardUriScheme,
                                               &shared,
                                               nullptr);
    });

    return shared.webContext;
}

} // namespace

struct WebKitGtkWebViewHost::State : public std::enable_shared_from_this<State> {
    WebKitWebView* webView{nullptr};
    WebKitUserContentManager* contentManager{nullptr};
    std::shared_ptr<pal::IMainThreadDispatcher> dispatcher;
    std::shared_ptr<pal::ILogger> logger;
    RpcRequestHandler rpcHandler;
    bool alive{true};
    bool initialLoaded{false};

    static gboolean onContextMenuSuppress(WebKitWebView*,
                                          WebKitContextMenu*,
                                          GdkEvent*,
                                          WebKitHitTestResult*,
                                          gpointer) {
        return TRUE;
    }

    static void onScriptMessageReceived(WebKitUserContentManager*,
                                        WebKitJavascriptResult* jsResult,
                                        gpointer userData) {
        auto* self = static_cast<State*>(userData);
        if (self == nullptr || !self->alive || !self->rpcHandler || jsResult == nullptr) {
            return;
        }

        JSCValue* jscVal = webkit_javascript_result_get_js_value(jsResult);
        if (jscVal == nullptr) {
            return;
        }
        gchar* rawStr = jsc_value_to_string(jscVal);
        if (rawStr == nullptr) {
            return;
        }
        std::string wrapperJson(rawStr);
        g_free(rawStr);

        const nlohmann::json wrapper = nlohmann::json::parse(wrapperJson, nullptr, false);
        if (wrapper.is_discarded() || !wrapper.is_object() ||
            !wrapper.contains("seq") || !wrapper["seq"].is_number_unsigned() ||
            !wrapper.contains("payload") || !wrapper["payload"].is_string()) {
            return;
        }

        const std::uint64_t seq = wrapper["seq"].get<std::uint64_t>();
        const std::string reqPayload = wrapper["payload"].get<std::string>();

        // PAL contract guarantee: capture weak_ptr<State> so destroyed/recreated WebViews never crash!
        std::weak_ptr<State> weakState = self->shared_from_this();
        auto mainDisp = self->dispatcher;

        pal::IWebViewHost::AsyncReplyFn safeReply =
            [weakState, mainDisp, seq](const std::string& respJson) {
                auto deliverOnMain = [weakState, seq, respJson]() {
                    auto locked = weakState.lock();
                    if (!locked || !locked->alive || locked->webView == nullptr) {
                        return;
                    }
                    const std::string jsLiteral = nlohmann::json(respJson).dump();
                    const std::string script = "window.__dailycard_rpc_resolve(" +
                                               std::to_string(seq) + ", " + jsLiteral + ");";
                    webkit_web_view_evaluate_javascript(locked->webView,
                                                        script.data(),
                                                        static_cast<gssize>(script.size()),
                                                        nullptr,
                                                        nullptr,
                                                        nullptr,
                                                        nullptr,
                                                        nullptr);
                };

                if (mainDisp->isMainThread()) {
                    deliverOnMain();
                } else {
                    mainDisp->postToMain(std::move(deliverOnMain));
                }
            };

        self->rpcHandler(reqPayload, std::move(safeReply));
    }
};

WebKitGtkWebViewHost::WebKitGtkWebViewHost(
    const std::filesystem::path& webUiDistDir,
    bool transparentBackground,
    bool suppressDefaultContextMenu,
    std::shared_ptr<pal::IMainThreadDispatcher> mainDispatcher,
    std::shared_ptr<pal::ILogger> logger)
    : state_(std::make_shared<State>()) {
    state_->dispatcher = std::move(mainDispatcher);
    state_->logger = std::move(logger);

    WebKitWebContext* webCtx = ensureSharedWebContext(webUiDistDir);
    state_->contentManager = webkit_user_content_manager_new();

    WebKitUserScript* bridgeScript = webkit_user_script_new(
        kBridgeBootstrapScript,
        WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
        WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START,
        nullptr,
        nullptr);
    webkit_user_content_manager_add_script(state_->contentManager, bridgeScript);
    webkit_user_script_unref(bridgeScript);

    g_signal_connect(state_->contentManager,
                     "script-message-received::dailycard_invoke",
                     G_CALLBACK(&State::onScriptMessageReceived),
                     state_.get());
    webkit_user_content_manager_register_script_message_handler(
        state_->contentManager, "dailycard_invoke");

    GtkWidget* viewWidget = GTK_WIDGET(g_object_new(WEBKIT_TYPE_WEB_VIEW,
                                                    "web-context",
                                                    webCtx,
                                                    "user-content-manager",
                                                    state_->contentManager,
                                                    nullptr));
    state_->webView = WEBKIT_WEB_VIEW(viewWidget);

    WebKitSettings* settings = webkit_web_view_get_settings(state_->webView);
    webkit_settings_set_enable_page_cache(settings, FALSE);
    const char* debugEnv = std::getenv("DAILYCARD_DEBUG_WEBVIEW");
    if (debugEnv != nullptr && std::strcmp(debugEnv, "1") == 0) {
        webkit_settings_set_enable_developer_extras(settings, TRUE);
        webkit_settings_set_enable_write_console_messages_to_stdout(settings, TRUE);
    }

    if (transparentBackground) {
        const GdkRGBA transparent{0.0, 0.0, 0.0, 0.0};
        webkit_web_view_set_background_color(state_->webView, &transparent);
    }

    if (suppressDefaultContextMenu) {
        g_signal_connect(state_->webView,
                         "context-menu",
                         G_CALLBACK(&State::onContextMenuSuppress),
                         nullptr);
    }

    gtk_widget_show(viewWidget);
}

WebKitGtkWebViewHost::~WebKitGtkWebViewHost() {
    if (state_ != nullptr) {
        state_->alive = false;
        if (state_->contentManager != nullptr) {
            g_signal_handlers_disconnect_by_data(state_->contentManager, state_.get());
            webkit_user_content_manager_unregister_script_message_handler(
                state_->contentManager, "dailycard_invoke");
            g_object_unref(state_->contentManager);
            state_->contentManager = nullptr;
        }
        state_->webView = nullptr;
    }
}

GtkWidget* WebKitGtkWebViewHost::widget() const noexcept {
    return state_->webView != nullptr ? GTK_WIDGET(state_->webView) : nullptr;
}

VoidResult WebKitGtkWebViewHost::navigateToRoute(const std::string& hashRoute) {
    if (!state_->alive || state_->webView == nullptr) {
        return fail(ErrorCode::PlatformError,
                    "WebKitGtkWebViewHost",
                    "WebView instance is no longer active");
    }

    std::string normalizedHash = hashRoute;
    if (normalizedHash.empty()) {
        normalizedHash = "#/";
    } else if (normalizedHash.front() != '#') {
        normalizedHash.insert(normalizedHash.begin(), '#');
    }

    const std::string fullUri = "dailycard://app/index.html" + normalizedHash;
    webkit_web_view_load_uri(state_->webView, fullUri.c_str());
    state_->initialLoaded = true;
    return VoidResult::ok();
}

void WebKitGtkWebViewHost::bindAsyncRpc(RpcRequestHandler handler) {
    state_->rpcHandler = std::move(handler);
}

void WebKitGtkWebViewHost::pushServerEvent(const std::string& eventJson) {
    if (!state_->alive || state_->webView == nullptr || !state_->initialLoaded) {
        return;
    }

    const std::string jsLiteral = nlohmann::json(eventJson).dump();
    const std::string script = "window.__dailycard_dispatch_event && window.__dailycard_dispatch_event(" +
                               jsLiteral + ");";
    webkit_web_view_evaluate_javascript(state_->webView,
                                        script.data(),
                                        static_cast<gssize>(script.size()),
                                        nullptr,
                                        nullptr,
                                        nullptr,
                                        nullptr,
                                        nullptr);
}

} // namespace dailycard::platform::linux_x11
