#pragma once

#include "dailycard/common/result.hpp"
#include "dailycard/domain/entities.hpp"
#include <cstdint>
#include <optional>

namespace dailycard::presentation {

struct ShellViewState {
    std::uint64_t stateVersion{0};
    domain::DomainSnapshot domain;
    bool minimizedToTray{false};
    bool cardVisible{false};
};

class IShellController {
public:
    virtual ~IShellController() = default;
    IShellController(const IShellController&) = delete;
    IShellController& operator=(const IShellController&) = delete;

    virtual VoidResult start() = 0;

    virtual Result<ShellViewState> getShellState() const = 0;
    virtual Result<ShellViewState> toggleCardVisible() = 0;
    virtual Result<ShellViewState> setCardVisible(bool visible) = 0;
    virtual Result<ShellViewState> setMinimizedToTray(
        bool minimized, std::optional<bool> openCardOnRestore = std::nullopt) = 0;
    virtual Result<ShellViewState> applyDomainUpdate(
        const domain::DomainSnapshot& domainSnap,
        std::optional<bool> forceCardVisible = std::nullopt) = 0;

    virtual void activatePrimaryView() = 0;
    virtual VoidResult openSettingsSurface(domain::SettingsTab tab) = 0;
    virtual bool beginPillDrag(int x, int y) = 0;
    virtual void movePillBy(int dx, int dy) = 0;
    virtual void shutdown() = 0;

protected:
    IShellController() = default;
};

} // namespace dailycard::presentation
