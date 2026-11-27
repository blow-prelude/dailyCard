#pragma once

#include "dailycard/pal/i_system_env.hpp"
#include "dailycard/ports/i_repositories.hpp"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>

namespace dailycard::persistence {

class JsonSeedCardLoader final : public ports::ISeedCardLoader {
public:
    explicit JsonSeedCardLoader(std::shared_ptr<pal::IPlatformPaths> paths);
    explicit JsonSeedCardLoader(std::filesystem::path seedFilePath);
    ~JsonSeedCardLoader() override = default;

    Result<std::vector<domain::CardGroup>> loadSeedGroups() override;

private:
    std::filesystem::path seedFilePath_;
};

class FilePromptTemplateStore final : public ports::IPromptStore {
public:
    static constexpr const char* kBuiltinPracticalId = "builtin-practical";
    static constexpr const char* kBuiltinDeepId = "builtin-deep";
    static constexpr std::size_t kMaxCustomTemplates = 50;

    explicit FilePromptTemplateStore(std::shared_ptr<pal::IPlatformPaths> paths);
    FilePromptTemplateStore(std::filesystem::path promptsDir,
                            std::filesystem::path configDir);
    ~FilePromptTemplateStore() override = default;

    Result<domain::PromptCatalog> loadCatalog() override;
    Result<domain::PromptTemplate> loadActivePrompt() override;
    Result<domain::PromptCatalog> selectActiveTemplate(const std::string& id) override;
    Result<domain::PromptCatalog> createCustomTemplate(const std::string& name,
                                                       const std::string& content,
                                                       bool setActive) override;
    Result<domain::PromptCatalog> updateCustomTemplate(const std::string& id,
                                                       const std::string& name,
                                                       const std::string& content) override;
    Result<domain::PromptCatalog> deleteCustomTemplate(const std::string& id) override;

private:
    struct PersistedState {
        std::string activeId{kBuiltinPracticalId};
        std::vector<domain::PromptTemplate> customTemplates;
    };

    Result<std::vector<domain::PromptTemplate>> loadBuiltinTemplatesLocked() const;
    Result<PersistedState> loadPersistedStateLocked() const;
    VoidResult savePersistedStateLocked(const PersistedState& state) const;
    domain::PromptCatalog assembleCatalogLocked(
        const std::vector<domain::PromptTemplate>& builtins,
        const PersistedState& state) const;

    std::filesystem::path promptsDir_;
    std::filesystem::path catalogFilePath_;
    std::filesystem::path legacyCustomPromptPath_;
    mutable std::mutex mutex_;
    std::uint64_t nextSeq_{0};
};

} // namespace dailycard::persistence
