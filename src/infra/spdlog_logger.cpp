#include "infra/spdlog_logger.hpp"

#include <spdlog/sinks/rotating_file_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>
#include <vector>

namespace dailycard::infra {

SpdlogLogger::SpdlogLogger(const pal::IPlatformPaths& paths, bool enableConsole) {
    initWithCacheDir(paths.cacheDir(), enableConsole);
}

SpdlogLogger::SpdlogLogger(const std::filesystem::path& cacheDir, bool enableConsole) {
    initWithCacheDir(cacheDir, enableConsole);
}

SpdlogLogger::~SpdlogLogger() {
    try {
        if (logger_ != nullptr) {
            logger_->flush();
        }
    } catch (...) {
    }
}

void SpdlogLogger::initWithCacheDir(const std::filesystem::path& cacheDir,
                                    bool enableConsole) noexcept {
    try {
        std::vector<spdlog::sink_ptr> sinks;
        if (enableConsole) {
            sinks.push_back(std::make_shared<spdlog::sinks::stdout_color_sink_mt>());
        }
        if (!cacheDir.empty()) {
            const auto logDir = cacheDir / "logs";
            std::error_code ec;
            std::filesystem::create_directories(logDir, ec);
            if (!ec) {
                const auto path = logDir / "dailycard.log";
#ifdef SPDLOG_WCHAR_FILENAMES
                const auto& logFile = path.native();
#else
                const auto logFile = path.string();
#endif
                constexpr std::size_t kMaxSize = 5U * 1024U * 1024U;
                constexpr std::size_t kMaxFiles = 3U;
                sinks.push_back(std::make_shared<spdlog::sinks::rotating_file_sink_mt>(
                    logFile, kMaxSize, kMaxFiles));
            }
        }
        if (!sinks.empty()) {
            logger_ = std::make_shared<spdlog::logger>("dailycard", sinks.begin(), sinks.end());
            logger_->set_level(spdlog::level::debug);
            // Flush immediately on debug and above so `tail -f dailycard.log` works in real time.
            logger_->flush_on(spdlog::level::debug);
            logger_->set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%^%l%$] %v");
        }
    } catch (...) {
        logger_.reset();
    }
}

void SpdlogLogger::log(pal::LogLevel level,
                       std::string_view component,
                       std::string_view message) noexcept {
    if (logger_ == nullptr) {
        return;
    }
    try {
        spdlog::level::level_enum spdLevel = spdlog::level::info;
        switch (level) {
            case pal::LogLevel::Trace:
                spdLevel = spdlog::level::trace;
                break;
            case pal::LogLevel::Debug:
                spdLevel = spdlog::level::debug;
                break;
            case pal::LogLevel::Info:
                spdLevel = spdlog::level::info;
                break;
            case pal::LogLevel::Warn:
                spdLevel = spdlog::level::warn;
                break;
            case pal::LogLevel::Error:
                spdLevel = spdlog::level::err;
                break;
        }
        std::string formatted;
        formatted.reserve(component.size() + message.size() + 4);
        formatted.push_back('[');
        formatted.append(component.data(), component.size());
        formatted.append("] ");
        formatted.append(message.data(), message.size());
        logger_->log(spdLevel, formatted);
    } catch (...) {
    }
}

} // namespace dailycard::infra
