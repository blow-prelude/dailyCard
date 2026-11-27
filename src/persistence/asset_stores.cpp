#include "persistence/asset_stores.hpp"

#include "dailycard/domain/card_text_policy.hpp"
#include <algorithm>
#include <chrono>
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
    : promptsDir_(paths->resourceDir() / "prompts"),
      catalogFilePath_(paths->configDir() / "prompt_templates.json"),
      legacyCustomPromptPath_(paths->configDir() / "custom_curator.md") {}

FilePromptTemplateStore::FilePromptTemplateStore(std::filesystem::path promptsDir,
                                                 std::filesystem::path configDir)
    : promptsDir_(std::move(promptsDir)),
      catalogFilePath_(configDir / "prompt_templates.json"),
      legacyCustomPromptPath_(configDir / "custom_curator.md") {}

Result<std::vector<domain::PromptTemplate>>
FilePromptTemplateStore::loadBuiltinTemplatesLocked() const {
    struct BuiltinSpec {
        const char* id;
        const char* name;
        const char* filename;
    };
    static constexpr BuiltinSpec kSpecs[] = {
        {kBuiltinPracticalId, "工程实战进阶（初中级实用）", "practical_curator.md"},
        {kBuiltinDeepId, "底层深水区追问（中高阶面试）", "default_curator.md"},
    };

    std::vector<domain::PromptTemplate> builtins;
    builtins.reserve(2U);

    for (const auto& spec : kSpecs) {
        auto rawRes = readTextFile(promptsDir_ / spec.filename, "FilePromptTemplateStore");
        if (!rawRes) {
            return Unexpected(rawRes.error());
        }
        const auto trimmed = domain::CardTextPolicy::trimAsciiWhitespace(*rawRes);
        if (trimmed.empty()) {
            return fail(ErrorCode::StorageIoError,
                        "FilePromptTemplateStore",
                        std::string("Built-in prompt template is empty: ") + spec.filename);
        }
        builtins.push_back(domain::PromptTemplate{spec.id, spec.name, trimmed, true});
    }
    return builtins;
}

Result<FilePromptTemplateStore::PersistedState>
FilePromptTemplateStore::loadPersistedStateLocked() const {
    PersistedState state;
    std::error_code ec;

    if (std::filesystem::exists(catalogFilePath_, ec) && !ec) {
        auto rawRes = readTextFile(catalogFilePath_, "FilePromptTemplateStore");
        if (!rawRes) {
            return Unexpected(rawRes.error());
        }
        const nlohmann::json root = nlohmann::json::parse(*rawRes, nullptr, false);
        if (root.is_discarded() || !root.is_object()) {
            return fail(ErrorCode::StorageIoError,
                        "FilePromptTemplateStore",
                        "Malformed prompt_templates.json");
        }

        if (root.contains("activeId") && root["activeId"].is_string()) {
            const auto aid =
                domain::CardTextPolicy::trimAsciiWhitespace(root["activeId"].get<std::string>());
            if (!aid.empty()) {
                state.activeId = aid;
            }
        }

        if (root.contains("customTemplates") && root["customTemplates"].is_array()) {
            std::set<std::string> seenIds{kBuiltinPracticalId, kBuiltinDeepId};
            for (const auto& item : root["customTemplates"]) {
                if (!item.is_object()) {
                    continue;
                }
                const auto id = domain::CardTextPolicy::trimAsciiWhitespace(
                    item.value("id", std::string{}));
                const auto name = domain::CardTextPolicy::trimAsciiWhitespace(
                    item.value("name", std::string{}));
                const auto content = domain::CardTextPolicy::trimAsciiWhitespace(
                    item.value("content", std::string{}));
                if (id.empty() || name.empty() || content.empty() || !seenIds.insert(id).second) {
                    continue;
                }
                state.customTemplates.push_back(domain::PromptTemplate{id, name, content, false});
            }
        }
        return state;
    }

    // Seamless migration from legacy single-file custom_curator.md
    ec.clear();
    if (std::filesystem::exists(legacyCustomPromptPath_, ec) && !ec) {
        auto legacyRes = readTextFile(legacyCustomPromptPath_, "FilePromptTemplateStore");
        if (legacyRes) {
            const auto trimmed = domain::CardTextPolicy::trimAsciiWhitespace(*legacyRes);
            if (!trimmed.empty()) {
                state.customTemplates.push_back(domain::PromptTemplate{
                    "custom-legacy", "自定义模板（已迁移）", trimmed, false});
                state.activeId = "custom-legacy";
            }
        }
    }

    return state;
}

VoidResult FilePromptTemplateStore::savePersistedStateLocked(const PersistedState& state) const {
    if (catalogFilePath_.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(catalogFilePath_.parent_path(), ec);
        if (ec) {
            return fail(ErrorCode::StorageIoError,
                        "FilePromptTemplateStore",
                        "Failed to create config directory: " + ec.message());
        }
    }

    nlohmann::json customArr = nlohmann::json::array();
    for (const auto& tpl : state.customTemplates) {
        customArr.push_back(nlohmann::json{
            {"id", tpl.id},
            {"name", tpl.name},
            {"content", tpl.content},
        });
    }

    const nlohmann::json root = {
        {"version", 1},
        {"activeId", state.activeId},
        {"customTemplates", std::move(customArr)},
    };

    const auto tmpPath = std::filesystem::path(catalogFilePath_.string() + ".tmp");
    {
        std::ofstream out(tmpPath, std::ios::out | std::ios::trunc | std::ios::binary);
        if (!out.is_open()) {
            return fail(ErrorCode::StorageIoError,
                        "FilePromptTemplateStore",
                        "Cannot write prompt catalog file: " + tmpPath.string());
        }
        out << root.dump(2) << "\n";
        out.flush();
        if (!out.good()) {
            return fail(ErrorCode::StorageIoError,
                        "FilePromptTemplateStore",
                        "Failed flushing prompt catalog file");
        }
    }

    std::error_code ec;
    std::filesystem::rename(tmpPath, catalogFilePath_, ec);
    if (ec) {
        std::error_code rmEc;
        std::filesystem::remove(catalogFilePath_, rmEc);
        ec.clear();
        std::filesystem::rename(tmpPath, catalogFilePath_, ec);
        if (ec) {
            return fail(ErrorCode::StorageIoError,
                        "FilePromptTemplateStore",
                        "Failed committing prompt catalog file: " + ec.message());
        }
    }
    return VoidResult::ok();
}

domain::PromptCatalog FilePromptTemplateStore::assembleCatalogLocked(
    const std::vector<domain::PromptTemplate>& builtins,
    const PersistedState& state) const {
    domain::PromptCatalog catalog;
    catalog.templates.reserve(builtins.size() + state.customTemplates.size());
    for (const auto& b : builtins) {
        catalog.templates.push_back(b);
    }
    for (const auto& c : state.customTemplates) {
        catalog.templates.push_back(c);
    }

    const bool activeExists =
        std::any_of(catalog.templates.begin(),
                    catalog.templates.end(),
                    [&state](const domain::PromptTemplate& t) { return t.id == state.activeId; });
    catalog.activeId = activeExists ? state.activeId : std::string(kBuiltinPracticalId);
    return catalog;
}

Result<domain::PromptCatalog> FilePromptTemplateStore::loadCatalog() {
    std::lock_guard<std::mutex> lock(mutex_);
    auto builtinsRes = loadBuiltinTemplatesLocked();
    if (!builtinsRes) {
        return Unexpected(builtinsRes.error());
    }
    auto stateRes = loadPersistedStateLocked();
    if (!stateRes) {
        return Unexpected(stateRes.error());
    }
    return assembleCatalogLocked(*builtinsRes, *stateRes);
}

Result<domain::PromptTemplate> FilePromptTemplateStore::loadActivePrompt() {
    auto catalogRes = loadCatalog();
    if (!catalogRes) {
        return Unexpected(catalogRes.error());
    }
    for (auto& tpl : catalogRes->templates) {
        if (tpl.id == catalogRes->activeId) {
            return std::move(tpl);
        }
    }
    return fail(ErrorCode::NotFound,
                "FilePromptTemplateStore",
                "Active prompt template not found");
}

Result<domain::PromptCatalog> FilePromptTemplateStore::selectActiveTemplate(
    const std::string& id) {
    const auto trimmedId = domain::CardTextPolicy::trimAsciiWhitespace(id);
    if (trimmedId.empty()) {
        return fail(ErrorCode::InvalidArgument,
                    "FilePromptTemplateStore",
                    "Template id must not be empty");
    }

    std::lock_guard<std::mutex> lock(mutex_);
    auto builtinsRes = loadBuiltinTemplatesLocked();
    if (!builtinsRes) {
        return Unexpected(builtinsRes.error());
    }
    auto stateRes = loadPersistedStateLocked();
    if (!stateRes) {
        return Unexpected(stateRes.error());
    }

    const bool isBuiltin = std::any_of(builtinsRes->begin(),
                                       builtinsRes->end(),
                                       [&trimmedId](const domain::PromptTemplate& t) {
                                           return t.id == trimmedId;
                                       });
    const bool isCustom = std::any_of(stateRes->customTemplates.begin(),
                                      stateRes->customTemplates.end(),
                                      [&trimmedId](const domain::PromptTemplate& t) {
                                          return t.id == trimmedId;
                                      });
    if (!isBuiltin && !isCustom) {
        return fail(ErrorCode::NotFound,
                    "FilePromptTemplateStore",
                    "未找到指定的 Prompt 模板: " + trimmedId);
    }

    stateRes->activeId = trimmedId;
    if (auto saveRes = savePersistedStateLocked(*stateRes); !saveRes) {
        return Unexpected(saveRes.error());
    }
    return assembleCatalogLocked(*builtinsRes, *stateRes);
}

Result<domain::PromptCatalog> FilePromptTemplateStore::createCustomTemplate(
    const std::string& name,
    const std::string& content,
    bool setActive) {
    const auto trimmedName = domain::CardTextPolicy::trimAsciiWhitespace(name);
    const auto trimmedContent = domain::CardTextPolicy::trimAsciiWhitespace(content);
    if (trimmedName.empty() || trimmedContent.empty()) {
        return fail(ErrorCode::InvalidArgument,
                    "FilePromptTemplateStore",
                    "模板名称与内容不能为空");
    }

    std::lock_guard<std::mutex> lock(mutex_);
    auto builtinsRes = loadBuiltinTemplatesLocked();
    if (!builtinsRes) {
        return Unexpected(builtinsRes.error());
    }
    auto stateRes = loadPersistedStateLocked();
    if (!stateRes) {
        return Unexpected(stateRes.error());
    }

    if (stateRes->customTemplates.size() >= kMaxCustomTemplates) {
        return fail(ErrorCode::InvalidArgument,
                    "FilePromptTemplateStore",
                    "自定义 Prompt 模板数量已达上限（50 份）");
    }

    const auto epochMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::system_clock::now().time_since_epoch())
                             .count();
    std::string newId;
    do {
        newId = "custom-" + std::to_string(epochMs) + "-" + std::to_string(++nextSeq_);
    } while (std::any_of(stateRes->customTemplates.begin(),
                         stateRes->customTemplates.end(),
                         [&newId](const domain::PromptTemplate& t) { return t.id == newId; }));

    stateRes->customTemplates.push_back(
        domain::PromptTemplate{newId, trimmedName, trimmedContent, false});
    if (setActive) {
        stateRes->activeId = newId;
    }

    if (auto saveRes = savePersistedStateLocked(*stateRes); !saveRes) {
        return Unexpected(saveRes.error());
    }
    return assembleCatalogLocked(*builtinsRes, *stateRes);
}

Result<domain::PromptCatalog> FilePromptTemplateStore::updateCustomTemplate(
    const std::string& id,
    const std::string& name,
    const std::string& content) {
    const auto trimmedId = domain::CardTextPolicy::trimAsciiWhitespace(id);
    const auto trimmedName = domain::CardTextPolicy::trimAsciiWhitespace(name);
    const auto trimmedContent = domain::CardTextPolicy::trimAsciiWhitespace(content);
    if (trimmedId.empty() || trimmedName.empty() || trimmedContent.empty()) {
        return fail(ErrorCode::InvalidArgument,
                    "FilePromptTemplateStore",
                    "模板 ID、名称与内容不能为空");
    }
    if (trimmedId == kBuiltinPracticalId || trimmedId == kBuiltinDeepId) {
        return fail(ErrorCode::InvalidArgument,
                    "FilePromptTemplateStore",
                    "内置预设模板不可直接覆盖，请新建自定义模板");
    }

    std::lock_guard<std::mutex> lock(mutex_);
    auto builtinsRes = loadBuiltinTemplatesLocked();
    if (!builtinsRes) {
        return Unexpected(builtinsRes.error());
    }
    auto stateRes = loadPersistedStateLocked();
    if (!stateRes) {
        return Unexpected(stateRes.error());
    }

    auto it = std::find_if(stateRes->customTemplates.begin(),
                           stateRes->customTemplates.end(),
                           [&trimmedId](const domain::PromptTemplate& t) {
                               return t.id == trimmedId;
                           });
    if (it == stateRes->customTemplates.end()) {
        return fail(ErrorCode::NotFound,
                    "FilePromptTemplateStore",
                    "未找到指定的自定义 Prompt 模板: " + trimmedId);
    }

    it->name = trimmedName;
    it->content = trimmedContent;

    if (auto saveRes = savePersistedStateLocked(*stateRes); !saveRes) {
        return Unexpected(saveRes.error());
    }
    return assembleCatalogLocked(*builtinsRes, *stateRes);
}

Result<domain::PromptCatalog> FilePromptTemplateStore::deleteCustomTemplate(
    const std::string& id) {
    const auto trimmedId = domain::CardTextPolicy::trimAsciiWhitespace(id);
    if (trimmedId.empty()) {
        return fail(ErrorCode::InvalidArgument,
                    "FilePromptTemplateStore",
                    "模板 ID 不能为空");
    }
    if (trimmedId == kBuiltinPracticalId || trimmedId == kBuiltinDeepId) {
        return fail(ErrorCode::InvalidArgument,
                    "FilePromptTemplateStore",
                    "内置预设模板不可删除");
    }

    std::lock_guard<std::mutex> lock(mutex_);
    auto builtinsRes = loadBuiltinTemplatesLocked();
    if (!builtinsRes) {
        return Unexpected(builtinsRes.error());
    }
    auto stateRes = loadPersistedStateLocked();
    if (!stateRes) {
        return Unexpected(stateRes.error());
    }

    auto it = std::find_if(stateRes->customTemplates.begin(),
                           stateRes->customTemplates.end(),
                           [&trimmedId](const domain::PromptTemplate& t) {
                               return t.id == trimmedId;
                           });
    if (it == stateRes->customTemplates.end()) {
        return fail(ErrorCode::NotFound,
                    "FilePromptTemplateStore",
                    "未找到指定的自定义 Prompt 模板: " + trimmedId);
    }

    stateRes->customTemplates.erase(it);
    if (stateRes->activeId == trimmedId) {
        stateRes->activeId = kBuiltinPracticalId;
    }

    if (auto saveRes = savePersistedStateLocked(*stateRes); !saveRes) {
        return Unexpected(saveRes.error());
    }
    return assembleCatalogLocked(*builtinsRes, *stateRes);
}

} // namespace dailycard::persistence
