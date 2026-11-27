#pragma once

#include "dailycard/common/result.hpp"
#include "dailycard/pal/i_system_env.hpp"
#include <filesystem>
#include <memory>
#include <string>

namespace dailycard::persistence {

class DatabaseManager {
public:
    explicit DatabaseManager(const pal::IPlatformPaths& paths);
    explicit DatabaseManager(std::string dbPathOrMemory);
    ~DatabaseManager();

    DatabaseManager(const DatabaseManager&) = delete;
    DatabaseManager& operator=(const DatabaseManager&) = delete;

    VoidResult initialize(const std::string& appliedAtIso = "2026-11-27T00:00:00Z");

    struct Impl;
    Impl& impl() noexcept { return *impl_; }
    const Impl& impl() const noexcept { return *impl_; }

private:
    std::string dbSpec_;
    std::unique_ptr<Impl> impl_;
};

} // namespace dailycard::persistence
