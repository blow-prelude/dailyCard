#pragma once

#include "dailycard/common/result.hpp"

namespace dailycard::ports {

struct ShellPreferences {
    int pillOffsetRight{24};
    int pillOffsetTop{48};
    bool minimizedToTray{false};
};

class IShellPreferencesStore {
public:
    virtual ~IShellPreferencesStore() = default;
    IShellPreferencesStore(const IShellPreferencesStore&) = delete;
    IShellPreferencesStore& operator=(const IShellPreferencesStore&) = delete;

    virtual Result<ShellPreferences> loadPreferences() = 0;
    virtual VoidResult savePreferences(const ShellPreferences& prefs) = 0;

protected:
    IShellPreferencesStore() = default;
};

} // namespace dailycard::ports
