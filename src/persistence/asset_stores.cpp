#include "persistence/asset_stores.hpp"

#include "dailycard/domain/card_text_policy.hpp"
#include <fstream>
#include <nlohmann/json.hpp>
#include <set>
#include <sstream>

namespace dailycard::persistence {

namespace {

Result<std::string> readTextFile(const std::filesystem::path& p, const char* comp) {
    std::ifstream in(p, std::ios::in | std::ios::binary);
    if (!in.is_open()) {
        return fail(ErrorCode::StorageIoError, comp, "Cannot open file: " + p.string());
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    if (in.bad()) {
        return fail(ErrorCode::StorageIoError, comp, "Failed while reading file: " + p.string());
    }
    return ss.str();
}

} // namespace

// --- JsonSeedCardLoader ---

JsonSeedCardLoader::JsonSeedCardLoader(std::shared_ptr<pal::IPlatformPaths> paths)
    : seedFilePath_(paths->resourceDir() / "seed_cards.json") {}

JsonSeedCardLoader::JsonSeedCardLoader(std::filesystem::path seedFilePath)
    : seedFilePath_(std::move(seedFilePath)) {}

Result<std::vector<domain::CardGroup>> JsonSeedCardLoader::loadSeedGroups() {
    auto rawRes = readTextFile(seedFilePath_, "JsonSeedCardLoader");
    if (!rawRes) {
        return fail(ErrorCode::SeedDataCorrupted,
                    "JsonSeedCardLoader",
                    rawRes.error().message);
    }

    const nlohmann::json root = nlohmann::json::parse(*rawRes, nullptr, false);
    if (root.is_discarded() || !root.is_array() || root.empty()) {
        return fail(ErrorCode::SeedDataCorrupted,
                    "JsonSeedCardLoader",
                    "seed_cards.json root must be a non-empty JSON array");
    }

    std::set<std::string> seenGroupIds;
    std::set<std::string> seenCardIds;
    std::set<std::string> seenTopicKeys;
    std::vector<domain::CardGroup> groups;
    groups.reserve(root.size());

    for (const auto& grpNode : root) {
        if (!grpNode.is_object()) {
            return fail(ErrorCode::SeedDataCorrupted,
                        "JsonSeedCardLoader",
                        "Each seed group must be a JSON object");
        }
        const std::string groupId = domain::CardTextPolicy::trimAsciiWhitespace(
            grpNode.value("groupId", std::string{}));
        const std::string dom = domain::CardTextPolicy::trimAsciiWhitespace(
            grpNode.value("domain", std::string{}));
        if (groupId.empty() || dom.empty() || !grpNode.contains("cards") ||
            !grpNode["cards"].is_array() || grpNode["cards"].size() != 3U) {
            return fail(ErrorCode::SeedDataCorrupted,
                        "JsonSeedCardLoader",
                        "Invalid group metadata or card count in seed group: " + groupId);
        }
        if (!seenGroupIds.insert(groupId).second) {
            return fail(ErrorCode::SeedDataCorrupted,
                        "JsonSeedCardLoader",
                        "Duplicate seed groupId: " + groupId);
        }

        domain::CardGroup group;
        group.groupId = groupId;
        group.domain = dom;
        group.cards.reserve(3U);

        const auto& cardsArr = grpNode["cards"];
        for (std::size_t s = 0; s < 3U; ++s) {
            const auto& cNode = cardsArr[s];
            if (!cNode.is_object()) {
                return fail(ErrorCode::SeedDataCorrupted,
                            "JsonSeedCardLoader",
                            "Seed card entry must be an object");
            }
            const int expectedStep = static_cast<int>(s + 1U);
            const int stepIndex = cNode.value("stepIndex", 0);
            const int stepTotal = cNode.value("stepTotal", 3);
            if (stepIndex != expectedStep || stepTotal != 3) {
                return fail(ErrorCode::SeedDataCorrupted,
                            "JsonSeedCardLoader",
                            "Seed card stepIndex must be 1..3 with stepTotal == 3");
            }

            domain::Card card;
            card.id = domain::CardTextPolicy::trimAsciiWhitespace(
                cNode.value("id", std::string{}));
            card.groupId = groupId;
            card.domain = dom;
            card.stepIndex = stepIndex;
            card.stepTotal = 3;
            card.title = domain::CardTextPolicy::trimAsciiWhitespace(
                cNode.value("title", std::string{}));
            card.body = domain::CardTextPolicy::trimAsciiWhitespace(
                cNode.value("body", std::string{}));
            card.sourceUrl = domain::CardTextPolicy::trimAsciiWhitespace(
                cNode.value("sourceUrl", std::string{}));
            card.topicKey = domain::CardTextPolicy::trimAsciiWhitespace(
                cNode.value("topicKey", std::string{}));
            if (card.topicKey.empty()) {
                card.topicKey = groupId + ".step" + std::to_string(stepIndex);
            }

            if (card.id.empty() || !seenCardIds.insert(card.id).second) {
                return fail(ErrorCode::SeedDataCorrupted,
                            "JsonSeedCardLoader",
                            "Empty or duplicate seed card id: " + card.id);
            }
            const auto normKey = domain::CardTextPolicy::normalizeFingerprintKey(card.topicKey);
            if (normKey.empty() || !seenTopicKeys.insert(normKey).second) {
                return fail(ErrorCode::SeedDataCorrupted,
                            "JsonSeedCardLoader",
                            "Duplicate seed topicKey: " + card.topicKey);
            }

            // Enforce the exact same title [1, 60] & body [50, 200] UTF-8 rule as online batches!
            auto visibleLenRes = domain::CardTextPolicy::validateTitleAndBody(
                card.title, card.body, ErrorCode::SeedDataCorrupted, "JsonSeedCardLoader");
            if (!visibleLenRes) {
                return Unexpected(visibleLenRes.error());
            }
            card.charCount = *visibleLenRes;

            group.cards.push_back(std::move(card));
        }
        groups.push_back(std::move(group));
    }

    return groups;
}

// --- FilePromptTemplateStore ---

FilePromptTemplateStore::FilePromptTemplateStore(std::shared_ptr<pal::IPlatformPaths> paths)
    : defaultPromptPath_(paths->resourceDir() / "prompts" / "default_curator.md"),
      customPromptPath_(paths->configDir() / "custom_curator.md") {}

FilePromptTemplateStore::FilePromptTemplateStore(std::filesystem::path defaultPromptPath,
                                                 std::filesystem::path customPromptPath)
    : defaultPromptPath_(std::move(defaultPromptPath)),
      customPromptPath_(std::move(customPromptPath)) {}

Result<domain::PromptDocument> FilePromptTemplateStore::loadPrompt() {
    std::error_code ec;
    if (std::filesystem::exists(customPromptPath_, ec) && !ec) {
        auto customRes = readTextFile(customPromptPath_, "FilePromptTemplateStore");
        if (customRes) {
            const auto trimmed = domain::CardTextPolicy::trimAsciiWhitespace(*customRes);
            if (!trimmed.empty()) {
                return domain::PromptDocument{trimmed, true};
            }
        }
    }

    auto defaultRes = readTextFile(defaultPromptPath_, "FilePromptTemplateStore");
    if (!defaultRes) {
        return Unexpected(defaultRes.error());
    }
    const auto trimmedDefault = domain::CardTextPolicy::trimAsciiWhitespace(*defaultRes);
    if (trimmedDefault.empty()) {
        return fail(ErrorCode::StorageIoError,
                    "FilePromptTemplateStore",
                    "Default curator prompt template is empty");
    }
    return domain::PromptDocument{trimmedDefault, false};
}

Result<domain::PromptDocument> FilePromptTemplateStore::saveCustomPrompt(
    const std::string& content) {
    const auto trimmed = domain::CardTextPolicy::trimAsciiWhitespace(content);
    if (trimmed.empty()) {
        return fail(ErrorCode::InvalidArgument,
                    "FilePromptTemplateStore",
                    "Custom prompt content must not be empty");
    }

    if (customPromptPath_.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(customPromptPath_.parent_path(), ec);
        if (ec) {
            return fail(ErrorCode::StorageIoError,
                        "FilePromptTemplateStore",
                        "Failed to create config directory: " + ec.message());
        }
    }

    std::ofstream out(customPromptPath_, std::ios::out | std::ios::trunc | std::ios::binary);
    if (!out.is_open()) {
        return fail(ErrorCode::StorageIoError,
                    "FilePromptTemplateStore",
                    "Cannot write custom prompt file: " + customPromptPath_.string());
    }
    out << trimmed << "\n";
    out.flush();
    if (!out.good()) {
        return fail(ErrorCode::StorageIoError,
                    "FilePromptTemplateStore",
                    "Failed flushing custom prompt file");
    }
    return domain::PromptDocument{trimmed, true};
}

Result<domain::PromptDocument> FilePromptTemplateStore::resetToDefault() {
    std::error_code ec;
    if (std::filesystem::exists(customPromptPath_, ec)) {
        std::filesystem::remove(customPromptPath_, ec);
        if (ec) {
            return fail(ErrorCode::StorageIoError,
                        "FilePromptTemplateStore",
                        "Failed removing custom prompt file: " + ec.message());
        }
    }
    return loadPrompt();
}

} // namespace dailycard::persistence
