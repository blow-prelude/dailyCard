#pragma once

#include "dailycard/pal/i_logger.hpp"
#include "dailycard/pal/i_system_env.hpp"
#include <filesystem>
#include <memory>

namespace spdlog {
class logger;
}

namespace dailycard::infra {

class SpdlogLogger final : public pal::ILogger {
public:
    explicit SpdlogLogger(const pal::IPlatformPaths& paths, bool enableConsole = true);
    explicit SpdlogLogger(const std::filesystem::path& cacheDir, bool enableConsole = true);
    ~SpdlogLogger() override;

    void log(pal::LogLevel level,
             std::string_view component,
             std::string_view message) noexcept override;

private:
    void initWithCacheDir(const std::filesystem::path& cacheDir, bool enableConsole) noexcept;

    std::shared_ptr<spdlog::logger> logger_;
};

} // namespace dailycard::infra
