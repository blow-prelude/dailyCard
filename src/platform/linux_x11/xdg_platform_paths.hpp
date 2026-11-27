#pragma once

#include "dailycard/pal/i_system_env.hpp"
#include <filesystem>

namespace dailycard::platform::linux_x11 {

class XdgPlatformPaths final : public pal::IPlatformPaths {
public:
    XdgPlatformPaths();
    ~XdgPlatformPaths() override = default;

    std::filesystem::path configDir() const override;
    std::filesystem::path dataDir() const override;
    std::filesystem::path cacheDir() const override;
    std::filesystem::path resourceDir() const override;
    VoidResult ensureDirectoriesExist() const override;

    std::filesystem::path webUiDistDir() const;

private:
    std::filesystem::path configDir_;
    std::filesystem::path dataDir_;
    std::filesystem::path cacheDir_;
    std::filesystem::path resourceDir_;
    std::filesystem::path webUiDistDir_;
};

} // namespace dailycard::platform::linux_x11
