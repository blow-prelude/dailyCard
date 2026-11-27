#pragma once

#include "dailycard/common/result.hpp"
#include <functional>
#include <string>
#include <vector>

namespace dailycard::pal {

enum class TrayIconState {
    Unchecked,
    CheckedIn
};

struct TrayMenuItem {
    std::string id;
    std::string label;
    bool enabled{true};
    bool isSeparator{false};
};

class ISystemTray {
public:
    virtual ~ISystemTray() = default;
    ISystemTray(const ISystemTray&) = delete;
    ISystemTray& operator=(const ISystemTray&) = delete;

    virtual VoidResult initialize(TrayIconState initialState, const std::string& tooltip) = 0;
    virtual void setIconState(TrayIconState state) = 0;
    virtual void setMenu(const std::vector<TrayMenuItem>& items) = 0;
    virtual void setMenuActionCallback(
        std::function<void(const std::string& itemId)> onTriggered) = 0;

protected:
    ISystemTray() = default;
};

} // namespace dailycard::pal
