#include "platform/linux_x11/ayatana_system_tray.hpp"

#include <gtk/gtk.h>
#include <libayatana-appindicator/app-indicator.h>
#include <string>
#include <utility>

namespace dailycard::platform::linux_x11 {

struct AyatanaSystemTray::Impl {
    std::filesystem::path iconsDir;
    AppIndicator* indicator{nullptr};
    GtkWidget* currentMenu{nullptr};
    std::function<void(const std::string&)> onAction;

    struct MenuItemBinding {
        Impl* owner{nullptr};
        std::string itemId;
    };

    static void destroyBinding(gpointer data, GClosure*) {
        delete static_cast<MenuItemBinding*>(data);
    }

    static void onMenuItemActivated(GtkMenuItem*, gpointer data) {
        auto* binding = static_cast<MenuItemBinding*>(data);
        if (binding != nullptr && binding->owner != nullptr && binding->owner->onAction) {
            binding->owner->onAction(binding->itemId);
        }
    }

    static const char* iconNameForState(pal::TrayIconState state) noexcept {
        return (state == pal::TrayIconState::CheckedIn) ? "dailycard-checked"
                                                        : "dailycard-unchecked";
    }
};

AyatanaSystemTray::AyatanaSystemTray(std::filesystem::path iconsDir)
    : impl_(std::make_unique<Impl>()) {
    impl_->iconsDir = std::move(iconsDir);
}

AyatanaSystemTray::~AyatanaSystemTray() {
    if (impl_->currentMenu != nullptr) {
        g_object_unref(impl_->currentMenu);
        impl_->currentMenu = nullptr;
    }
    if (impl_->indicator != nullptr) {
        g_object_unref(impl_->indicator);
        impl_->indicator = nullptr;
    }
}

VoidResult AyatanaSystemTray::initialize(pal::TrayIconState initialState,
                                         const std::string& tooltip) {
    if (impl_->indicator != nullptr) {
        return VoidResult::ok();
    }

    impl_->indicator = app_indicator_new("com.dailycard.desktop",
                                         Impl::iconNameForState(initialState),
                                         APP_INDICATOR_CATEGORY_APPLICATION_STATUS);
    if (impl_->indicator == nullptr) {
        return fail(ErrorCode::PlatformError,
                    "AyatanaSystemTray",
                    "app_indicator_new returned null");
    }

    if (!impl_->iconsDir.empty()) {
        app_indicator_set_icon_theme_path(impl_->indicator, impl_->iconsDir.c_str());
    }
    app_indicator_set_title(impl_->indicator, tooltip.empty() ? "DailyCard" : tooltip.c_str());
    app_indicator_set_status(impl_->indicator, APP_INDICATOR_STATUS_ACTIVE);

    // AppIndicator requires a non-null GtkMenu before rendering the top-bar icon.
    setMenu({{"open_today", "展开今日知识卡", true, false}});
    return VoidResult::ok();
}

void AyatanaSystemTray::setIconState(pal::TrayIconState state) {
    if (impl_->indicator == nullptr) {
        return;
    }
    const char* desc = (state == pal::TrayIconState::CheckedIn) ? "今日已打卡" : "今日待打卡";
    app_indicator_set_icon_full(impl_->indicator, Impl::iconNameForState(state), desc);
}

void AyatanaSystemTray::setMenu(const std::vector<pal::TrayMenuItem>& items) {
    if (impl_->indicator == nullptr) {
        return;
    }

    GtkWidget* menu = gtk_menu_new();
    g_object_ref_sink(menu);

    for (const auto& spec : items) {
        GtkWidget* widget = nullptr;
        if (spec.isSeparator) {
            widget = gtk_separator_menu_item_new();
        } else {
            widget = gtk_menu_item_new_with_label(spec.label.c_str());
            gtk_widget_set_sensitive(widget, spec.enabled ? TRUE : FALSE);
            if (!spec.id.empty()) {
                auto* binding = new Impl::MenuItemBinding{impl_.get(), spec.id};
                g_signal_connect_data(widget,
                                      "activate",
                                      G_CALLBACK(&Impl::onMenuItemActivated),
                                      binding,
                                      &Impl::destroyBinding,
                                      static_cast<GConnectFlags>(0));
            }
        }
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), widget);
    }

    gtk_widget_show_all(menu);
    app_indicator_set_menu(impl_->indicator, GTK_MENU(menu));

    if (impl_->currentMenu != nullptr) {
        g_object_unref(impl_->currentMenu);
    }
    impl_->currentMenu = menu;
}

void AyatanaSystemTray::setMenuActionCallback(
    std::function<void(const std::string& itemId)> onTriggered) {
    impl_->onAction = std::move(onTriggered);
}

} // namespace dailycard::platform::linux_x11
