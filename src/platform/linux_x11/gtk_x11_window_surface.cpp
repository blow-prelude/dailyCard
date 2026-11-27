#include "platform/linux_x11/gtk_x11_window_surface.hpp"
#include "platform/linux_x11/webkit_gtk_webview_host.hpp"

#include <cairo.h>
#include <gtk/gtk.h>
#include <utility>

namespace dailycard::platform::linux_x11 {

struct GtkX11WindowSurface::Impl {
    pal::SurfaceRole role{pal::SurfaceRole::FloatingPill};
    GtkWidget* window{nullptr};
    std::unique_ptr<WebKitGtkWebViewHost> webViewHost;
    pal::Rect bounds{};
    bool visible{false};
    guint focusDebounceSourceId{0};
    std::function<void()> onFocusLost;
    std::function<bool()> onCloseRequested;

    static gboolean onDrawTransparent(GtkWidget*, cairo_t* cr, gpointer) {
        cairo_save(cr);
        cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.0);
        cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
        cairo_paint(cr);
        cairo_restore(cr);
        // Return FALSE so GTK continues propagating draw to the child WebKitWebView!
        return FALSE;
    }

    static gboolean onConfigureEvent(GtkWidget*, GdkEventConfigure* event, gpointer userData) {
        auto* self = static_cast<Impl*>(userData);
        if (self != nullptr && event != nullptr) {
            self->bounds.width = event->width;
            self->bounds.height = event->height;
            if (self->role == pal::SurfaceRole::SettingsDialog) {
                self->bounds.x = event->x;
                self->bounds.y = event->y;
            }
        }
        return FALSE;
    }

    static gboolean onDeferredFocusCheck(gpointer userData) {
        auto* self = static_cast<Impl*>(userData);
        if (self == nullptr) {
            return G_SOURCE_REMOVE;
        }
        self->focusDebounceSourceId = 0;
        if (self->visible && self->window != nullptr &&
            !gtk_window_has_toplevel_focus(GTK_WINDOW(self->window)) && self->onFocusLost) {
            self->onFocusLost();
        }
        return G_SOURCE_REMOVE;
    }

    static gboolean onFocusOutEvent(GtkWidget*, GdkEventFocus*, gpointer userData) {
        auto* self = static_cast<Impl*>(userData);
        if (self != nullptr && self->visible && self->onFocusLost) {
            if (self->focusDebounceSourceId != 0) {
                g_source_remove(self->focusDebounceSourceId);
            }
            // 80ms debounce eliminates focus-out vs pill-click race on X11.
            self->focusDebounceSourceId =
                g_timeout_add(80, &Impl::onDeferredFocusCheck, self);
        }
        return FALSE;
    }

    static gboolean onDeleteEvent(GtkWidget*, GdkEvent*, gpointer userData) {
        auto* self = static_cast<Impl*>(userData);
        if (self != nullptr && self->onCloseRequested) {
            // Note: onCloseRequested may destroy *this (ShellCoordinator::closeSettingsSurface)!
            auto cb = self->onCloseRequested;
            (void)cb();
            // Return TRUE to prevent GTK from running default destroy on an already-freed widget.
            return TRUE;
        }
        return FALSE;
    }
};

GtkX11WindowSurface::GtkX11WindowSurface(
    const pal::WindowCreateSpec& spec,
    const std::filesystem::path& webUiDistDir,
    std::shared_ptr<pal::IMainThreadDispatcher> mainDispatcher,
    std::shared_ptr<pal::ILogger> logger)
    : impl_(std::make_unique<Impl>()) {
    impl_->role = spec.role;
    impl_->bounds = spec.initialBounds;

    const bool isFramelessTransparent = (spec.role == pal::SurfaceRole::FloatingPill ||
                                         spec.role == pal::SurfaceRole::CardPopover);

    impl_->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GtkWindow* gtkWin = GTK_WINDOW(impl_->window);

    gtk_window_set_title(gtkWin, spec.title.empty() ? "DailyCard" : spec.title.c_str());
    gtk_window_set_default_size(gtkWin, spec.initialBounds.width, spec.initialBounds.height);
    gtk_window_set_resizable(gtkWin, spec.resizable ? TRUE : FALSE);

    if (!spec.resizable) {
        gtk_widget_set_size_request(
            impl_->window, spec.initialBounds.width, spec.initialBounds.height);
    } else {
        gtk_widget_set_size_request(impl_->window, 620, 440);
    }

    if (isFramelessTransparent) {
        GdkScreen* screen = gtk_widget_get_screen(impl_->window);
        if (screen != nullptr) {
            GdkVisual* rgbaVisual = gdk_screen_get_rgba_visual(screen);
            if (rgbaVisual != nullptr) {
                gtk_widget_set_visual(impl_->window, rgbaVisual);
            }
        }

        GtkCssProvider* css = gtk_css_provider_new();
        gtk_css_provider_load_from_data(
            css,
            "window, window.background, decoration { background: transparent; border: none; "
            "box-shadow: none; }",
            -1,
            nullptr);
        gtk_style_context_add_provider(gtk_widget_get_style_context(impl_->window),
                                       GTK_STYLE_PROVIDER(css),
                                       GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(css);

        gtk_widget_set_app_paintable(impl_->window, TRUE);
        g_signal_connect(
            impl_->window, "draw", G_CALLBACK(&Impl::onDrawTransparent), impl_.get());

        gtk_window_set_decorated(gtkWin, FALSE);
        gtk_window_set_keep_above(gtkWin, TRUE);
        gtk_window_set_skip_taskbar_hint(gtkWin, TRUE);
        gtk_window_set_skip_pager_hint(gtkWin, TRUE);
        gtk_window_set_type_hint(gtkWin, GDK_WINDOW_TYPE_HINT_UTILITY);

        if (spec.role == pal::SurfaceRole::FloatingPill) {
            gtk_window_stick(gtkWin);
            gtk_window_set_accept_focus(gtkWin, FALSE);
            gtk_window_set_focus_on_map(gtkWin, FALSE);
        } else {
            gtk_window_set_accept_focus(gtkWin, TRUE);
            g_signal_connect(
                impl_->window, "focus-out-event", G_CALLBACK(&Impl::onFocusOutEvent), impl_.get());
        }
    }

    g_signal_connect(
        impl_->window, "configure-event", G_CALLBACK(&Impl::onConfigureEvent), impl_.get());
    g_signal_connect(
        impl_->window, "delete-event", G_CALLBACK(&Impl::onDeleteEvent), impl_.get());

    impl_->webViewHost = std::make_unique<WebKitGtkWebViewHost>(
        webUiDistDir,
        isFramelessTransparent,
        isFramelessTransparent,
        std::move(mainDispatcher),
        std::move(logger));

    if (impl_->webViewHost->widget() != nullptr) {
        gtk_container_add(GTK_CONTAINER(impl_->window), impl_->webViewHost->widget());
    }

    gtk_window_move(gtkWin, spec.initialBounds.x, spec.initialBounds.y);
    if (spec.visibleOnCreate) {
        show();
    }
}

GtkX11WindowSurface::~GtkX11WindowSurface() {
    if (impl_->focusDebounceSourceId != 0) {
        g_source_remove(impl_->focusDebounceSourceId);
        impl_->focusDebounceSourceId = 0;
    }
    if (impl_->window != nullptr) {
        g_signal_handlers_disconnect_by_data(impl_->window, impl_.get());
    }
    impl_->webViewHost.reset();
    if (impl_->window != nullptr) {
        gtk_widget_destroy(impl_->window);
        impl_->window = nullptr;
    }
}

void GtkX11WindowSurface::show() {
    if (impl_->window == nullptr) {
        return;
    }
    GtkWindow* gtkWin = GTK_WINDOW(impl_->window);
    gtk_window_move(gtkWin, impl_->bounds.x, impl_->bounds.y);
    gtk_widget_show(impl_->window);
    gtk_window_move(gtkWin, impl_->bounds.x, impl_->bounds.y);
    if (impl_->role == pal::SurfaceRole::FloatingPill ||
        impl_->role == pal::SurfaceRole::CardPopover) {
        gtk_window_set_keep_above(gtkWin, TRUE);
    }
    impl_->visible = true;
}

void GtkX11WindowSurface::hide() {
    if (impl_->window == nullptr) {
        return;
    }
    if (impl_->focusDebounceSourceId != 0) {
        g_source_remove(impl_->focusDebounceSourceId);
        impl_->focusDebounceSourceId = 0;
    }
    gtk_widget_hide(impl_->window);
    impl_->visible = false;
}

void GtkX11WindowSurface::presentAndFocus() {
    if (impl_->window == nullptr) {
        return;
    }
    show();
    if (impl_->role != pal::SurfaceRole::FloatingPill) {
        gtk_window_present(GTK_WINDOW(impl_->window));
    }
}

bool GtkX11WindowSurface::isVisible() const {
    return impl_->visible;
}

void GtkX11WindowSurface::setPosition(int x, int y) {
    impl_->bounds.x = x;
    impl_->bounds.y = y;
    if (impl_->window != nullptr) {
        gtk_window_move(GTK_WINDOW(impl_->window), x, y);
    }
}

void GtkX11WindowSurface::moveBy(int dx, int dy) {
    setPosition(impl_->bounds.x + dx, impl_->bounds.y + dy);
}

pal::Rect GtkX11WindowSurface::getBounds() const {
    return impl_->bounds;
}

void GtkX11WindowSurface::setFocusLostCallback(std::function<void()> onFocusLost) {
    impl_->onFocusLost = std::move(onFocusLost);
}

void GtkX11WindowSurface::setCloseRequestedCallback(std::function<bool()> onCloseRequested) {
    impl_->onCloseRequested = std::move(onCloseRequested);
}

pal::IWebViewHost& GtkX11WindowSurface::webView() {
    return *impl_->webViewHost;
}

// --- GtkX11WindowManager ---

GtkX11WindowManager::GtkX11WindowManager(
    std::filesystem::path webUiDistDir,
    std::shared_ptr<pal::IMainThreadDispatcher> mainDispatcher,
    std::shared_ptr<pal::ILogger> logger)
    : webUiDistDir_(std::move(webUiDistDir)),
      mainDispatcher_(std::move(mainDispatcher)),
      logger_(std::move(logger)) {}

Result<std::unique_ptr<pal::IWindowSurface>> GtkX11WindowManager::createSurface(
    const pal::WindowCreateSpec& spec) {
    std::error_code ec;
    if (!std::filesystem::exists(webUiDistDir_ / "index.html", ec)) {
        return fail(ErrorCode::PlatformError,
                    "GtkX11WindowManager",
                    "Frontend bundle missing index.html at: " + webUiDistDir_.string());
    }
    return std::unique_ptr<pal::IWindowSurface>(std::make_unique<GtkX11WindowSurface>(
        spec, webUiDistDir_, mainDispatcher_, logger_));
}

} // namespace dailycard::platform::linux_x11
