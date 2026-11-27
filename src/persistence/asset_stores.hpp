#pragma once

#include "dailycard/pal/i_system_env.hpp"
#include "dailycard/ports/i_repositories.hpp"
#include <filesystem>
#include <memory>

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
    explicit FilePromptTemplateStore(std::shared_ptr<pal::IPlatformPaths> paths);
    FilePromptTemplateStore(std::filesystem::path defaultPromptPath,
                            std::filesystem::path customPromptPath);
    ~FilePromptTemplateStore() override = default;

    Result<domain::PromptDocument> loadPrompt() override;
    Result<domain::PromptDocument> saveCustomPrompt(const std::string& content) override;
    Result<domain::PromptDocument> resetToDefault() override;

private:
    std::filesystem::path defaultPromptPath_;
    std::filesystem::path customPromptPath_;
};

} // namespace dailycard::persistence
