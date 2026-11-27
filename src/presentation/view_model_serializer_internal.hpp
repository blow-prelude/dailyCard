#pragma once

#include "dailycard/domain/entities.hpp"
#include "dailycard/presentation/i_shell_controller.hpp"
#include "presentation/view_model_serializer.hpp"
#include <nlohmann/json.hpp>
#include <vector>

namespace dailycard::presentation {

nlohmann::json toJsonCard(const domain::Card& card);
nlohmann::json toJsonShellSnapshot(const ShellViewState& state);
nlohmann::json toJsonAppSettings(const domain::AppSettings& settings);
Result<domain::AppSettings> fromJsonAppSettings(const nlohmann::json& j);
nlohmann::json toJsonPromptCatalog(const domain::PromptCatalog& catalog);
nlohmann::json toJsonHistoryList(const std::vector<domain::HistoryItem>& items);
nlohmann::json toJsonConnectionReport(const domain::ConnectionTestReport& report);

} // namespace dailycard::presentation
