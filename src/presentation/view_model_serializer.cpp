#include "presentation/view_model_serializer.hpp"
#include "presentation/view_model_serializer_internal.hpp"

namespace dailycard::presentation {

const char* ViewModelSerializer::pillStateToString(domain::PillVisualState state) noexcept {
    switch (state) {
        case domain::PillVisualState::Unchecked:
            return "unchecked";
        case domain::PillVisualState::CheckedIn:
            return "checked_in";
        case domain::PillVisualState::Unconfigured:
            return "unconfigured";
        case domain::PillVisualState::SyncError:
            return "sync_error";
    }
    return "unchecked";
}

const char* ViewModelSerializer::themeModeToString(domain::ThemeMode mode) noexcept {
    switch (mode) {
        case domain::ThemeMode::Light:
            return "light";
        case domain::ThemeMode::Dark:
            return "dark";
        case domain::ThemeMode::System:
            return "system";
    }
    return "light";
}

Result<domain::ThemeMode> ViewModelSerializer::parseThemeMode(std::string_view rawTheme) {
    if (rawTheme == "light") {
        return domain::ThemeMode::Light;
    }
    if (rawTheme == "dark") {
        return domain::ThemeMode::Dark;
    }
    if (rawTheme == "system") {
        return domain::ThemeMode::System;
    }
    return fail(ErrorCode::InvalidArgument,
                "ViewModelSerializer",
                "Invalid theme mode: " + std::string(rawTheme));
}

const char* ViewModelSerializer::consumeReasonToString(domain::ConsumeReason reason) noexcept {
    return (reason == domain::ConsumeReason::CheckedIn) ? "checked_in" : "marked_known";
}

Result<domain::ConsumeReason> ViewModelSerializer::parseConsumeReason(std::string_view rawReason) {
    if (rawReason == "checked_in") {
        return domain::ConsumeReason::CheckedIn;
    }
    if (rawReason == "marked_known") {
        return domain::ConsumeReason::MarkedKnown;
    }
    return fail(ErrorCode::InvalidArgument,
                "ViewModelSerializer",
                "Invalid consume reason: " + std::string(rawReason));
}

const char* ViewModelSerializer::settingsTabToString(domain::SettingsTab tab) noexcept {
    switch (tab) {
        case domain::SettingsTab::Config:
            return "config";
        case domain::SettingsTab::Prompt:
            return "prompt";
        case domain::SettingsTab::Footprint:
            return "footprint";
    }
    return "config";
}

Result<domain::SettingsTab> ViewModelSerializer::parseSettingsTab(std::string_view rawTab) {
    if (rawTab.empty() || rawTab == "config") {
        return domain::SettingsTab::Config;
    }
    if (rawTab == "prompt") {
        return domain::SettingsTab::Prompt;
    }
    if (rawTab == "footprint") {
        return domain::SettingsTab::Footprint;
    }
    return fail(ErrorCode::InvalidArgument,
                "ViewModelSerializer",
                "Invalid settings tab: " + std::string(rawTab));
}

nlohmann::json toJsonCard(const domain::Card& card) {
    return nlohmann::json{
        {"id", card.id},
        {"groupId", card.groupId},
        {"domain", card.domain},
        {"stepIndex", card.stepIndex},
        {"stepTotal", card.stepTotal},
        {"title", card.title},
        {"body", card.body},
        {"charCount", card.charCount},
        {"sourceUrl", card.sourceUrl}
    };
}

nlohmann::json toJsonShellSnapshot(const ShellViewState& state) {
    const auto& d = state.domain;
    return nlohmann::json{
        {"stateVersion", state.stateVersion},
        {"cycleId", d.cycleId},
        {"checkedInToday", d.checkedInToday},
        {"pillState", ViewModelSerializer::pillStateToString(d.pillState)},
        {"minimizedToTray", state.minimizedToTray},
        {"cardVisible", state.cardVisible},
        {"currentCard", d.currentCard.has_value() ? toJsonCard(*d.currentCard) : nlohmann::json(nullptr)},
        {"bufferedCount", d.bufferedCount},
        {"learnedTotalCount", d.learnedTotalCount},
        {"streakDays", d.streakDays},
        {"isReplenishing", d.isReplenishing},
        {"replenishStage",
         d.replenishStage.has_value() ? nlohmann::json(*d.replenishStage) : nlohmann::json(nullptr)},
        {"lastSyncError",
         d.lastSyncError.has_value() ? nlohmann::json(*d.lastSyncError) : nlohmann::json(nullptr)},
        {"theme", ViewModelSerializer::themeModeToString(d.theme)},
        {"dailyResetTime", d.dailyResetTime}
    };
}

nlohmann::json toJsonAppSettings(const domain::AppSettings& settings) {
    return nlohmann::json{
        {"anthropicBaseUrl", settings.llm.baseUrl},
        {"anthropicApiKey", settings.llm.apiKey},
        {"anthropicModel", settings.llm.model},
        {"searxngBaseUrl", settings.search.searxngBaseUrl},
        {"dailyResetTime", settings.dailyResetTime},
        {"theme", ViewModelSerializer::themeModeToString(settings.theme)}
    };
}

Result<domain::AppSettings> fromJsonAppSettings(const nlohmann::json& j) {
    if (!j.is_object()) {
        return fail(ErrorCode::InvalidArgument,
                    "ViewModelSerializer",
                    "Settings params must be a JSON object");
    }

    static constexpr const char* kRequiredStringKeys[] = {
        "anthropicBaseUrl", "anthropicApiKey", "anthropicModel",
        "searxngBaseUrl",   "dailyResetTime",  "theme"
    };
    for (const char* k : kRequiredStringKeys) {
        if (!j.contains(k) || !j[k].is_string()) {
            return fail(ErrorCode::InvalidArgument,
                        "ViewModelSerializer",
                        std::string("Missing or non-string settings field: ") + k);
        }
    }

    auto themeRes = ViewModelSerializer::parseThemeMode(j["theme"].get<std::string>());
    if (!themeRes) {
        return Unexpected(themeRes.error());
    }

    domain::AppSettings out;
    out.llm.baseUrl = j["anthropicBaseUrl"].get<std::string>();
    out.llm.apiKey = j["anthropicApiKey"].get<std::string>();
    out.llm.model = j["anthropicModel"].get<std::string>();
    out.search.searxngBaseUrl = j["searxngBaseUrl"].get<std::string>();
    out.dailyResetTime = j["dailyResetTime"].get<std::string>();
    out.theme = *themeRes;
    return out;
}

nlohmann::json toJsonPromptCatalog(const domain::PromptCatalog& catalog) {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& tpl : catalog.templates) {
        arr.push_back(nlohmann::json{
            {"id", tpl.id},
            {"name", tpl.name},
            {"content", tpl.content},
            {"isBuiltin", tpl.isBuiltin}
        });
    }
    return nlohmann::json{
        {"activeId", catalog.activeId},
        {"templates", std::move(arr)}
    };
}

nlohmann::json toJsonHistoryList(const std::vector<domain::HistoryItem>& items) {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& item : items) {
        arr.push_back(nlohmann::json{
            {"card", toJsonCard(item.card)},
            {"reason", ViewModelSerializer::consumeReasonToString(item.reason)},
            {"consumedAt", item.consumedAtIso},
            {"cycleId", item.cycleId}
        });
    }
    return arr;
}

nlohmann::json toJsonConnectionReport(const domain::ConnectionTestReport& report) {
    return nlohmann::json{
        {"ok", report.ok},
        {"latencyMs", report.latencyMs},
        {"message", report.message}
    };
}

std::string ViewModelSerializer::serializeShellSnapshotJson(const ShellViewState& state) {
    return toJsonShellSnapshot(state).dump();
}

std::string ViewModelSerializer::serializeStateUpdatedEventJson(const ShellViewState& state) {
    return nlohmann::json{
        {"event", "shell.stateUpdated"},
        {"payload", toJsonShellSnapshot(state)}
    }.dump();
}

std::string ViewModelSerializer::serializeOpenTabEventJson(domain::SettingsTab tab) {
    return nlohmann::json{
        {"event", "settings.openTabRequested"},
        {"payload", {{"tab", settingsTabToString(tab)}}}
    }.dump();
}

} // namespace dailycard::presentation
