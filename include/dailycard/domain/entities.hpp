#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace dailycard::domain {

enum class PillVisualState { Unchecked, CheckedIn, Unconfigured, SyncError };
enum class ThemeMode { Light, Dark, System };
enum class ConsumeReason { CheckedIn, MarkedKnown };
enum class SettingsTab { Config, Prompt, Footprint };

struct Card {
    std::string id;
    std::string groupId;
    std::string domain;
    int stepIndex{1};
    int stepTotal{3};
    std::string title;
    std::string body;
    std::size_t charCount{0};
    std::string topicKey;
    std::string sourceUrl;
};

struct CardGroup {
    std::string groupId;
    std::string domain;
    std::vector<Card> cards;
};

struct TopicFingerprint {
    std::string domain;
    std::string topicKey;
    std::string title;
};

struct LlmConfig {
    std::string baseUrl{"https://api.anthropic.com"};
    std::string apiKey;
    std::string model{"claude-sonnet-4-6"};

    bool isConfigured() const noexcept { return !baseUrl.empty() && !apiKey.empty(); }
};

struct SearchConfig {
    std::string searxngBaseUrl;
};

struct AppSettings {
    LlmConfig llm;
    SearchConfig search;
    std::string dailyResetTime{"13:30"};
    ThemeMode theme{ThemeMode::Light};
};

struct DomainSnapshot {
    std::uint64_t domainRevision{0};
    std::string cycleId;
    bool checkedInToday{false};
    PillVisualState pillState{PillVisualState::Unchecked};
    std::optional<Card> currentCard;
    std::size_t bufferedCount{0};
    std::size_t learnedTotalCount{0};
    int streakDays{0};
    bool isReplenishing{false};
    std::optional<std::string> replenishStage;
    std::optional<std::string> lastSyncError;
    ThemeMode theme{ThemeMode::Light};
    std::string dailyResetTime{"13:30"};
};

struct HistoryItem {
    Card card;
    ConsumeReason reason{ConsumeReason::CheckedIn};
    std::string consumedAtIso;
    std::string cycleId;
};

struct HistoryFilter {
    std::string keyword;
    std::string domain{"all"};
    std::optional<ConsumeReason> reason;
    std::size_t limit{200};
};

struct PromptTemplate {
    std::string id;
    std::string name;
    std::string content;
    bool isBuiltin{false};
};

struct PromptCatalog {
    std::string activeId;
    std::vector<PromptTemplate> templates;
};

struct SearchTopicPlan {
    std::string domain;
    std::string focusSummary;
    std::vector<std::string> searchQueries;
};

struct ConnectionTestReport {
    bool ok{false};
    int latencyMs{0};
    std::string message;
};

} // namespace dailycard::domain
