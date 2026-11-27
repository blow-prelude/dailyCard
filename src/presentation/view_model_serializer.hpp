#pragma once

#include "dailycard/common/result.hpp"
#include "dailycard/domain/entities.hpp"
#include "dailycard/presentation/i_shell_controller.hpp"
#include <string>
#include <string_view>
#include <vector>

namespace dailycard::presentation {

class ViewModelSerializer {
public:
    static std::string serializeShellSnapshotJson(const ShellViewState& state);
    static std::string serializeStateUpdatedEventJson(const ShellViewState& state);
    static std::string serializeOpenTabEventJson(domain::SettingsTab tab);

    static Result<domain::SettingsTab> parseSettingsTab(std::string_view rawTab);
    static const char* settingsTabToString(domain::SettingsTab tab) noexcept;
    static Result<domain::ThemeMode> parseThemeMode(std::string_view rawTheme);
    static const char* themeModeToString(domain::ThemeMode mode) noexcept;
    static Result<domain::ConsumeReason> parseConsumeReason(std::string_view rawReason);
    static const char* consumeReasonToString(domain::ConsumeReason reason) noexcept;
    static const char* pillStateToString(domain::PillVisualState state) noexcept;
};

} // namespace dailycard::presentation
