#pragma once

#include "dailycard/pal/i_system_tray.hpp"
#include <filesystem>
#include <memory>

namespace dailycard::platform::linux_x11 {

class AyatanaSystemTray final : public pal::ISystemTray {
public:
    explicit AyatanaSystemTray(std::filesystem::path iconsDir);
    ~AyatanaSystemTray() override;

    VoidResult initialize(pal::TrayIconState initialState, const std::string& tooltip) override;
    void setIconState(pal::TrayIconState state) override;
    void setMenu(const std::vector<pal::TrayMenuItem>& items) override;
    void setMenuActionCallback(
        std::function<void(const std::string& itemId)> onTriggered) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace dailycard::platform::linux_x11
