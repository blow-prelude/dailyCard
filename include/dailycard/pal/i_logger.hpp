#pragma once

#include <string_view>

namespace dailycard::pal {

enum class LogLevel { Trace, Debug, Info, Warn, Error };

class ILogger {
public:
    virtual ~ILogger() = default;
    ILogger(const ILogger&) = delete;
    ILogger& operator=(const ILogger&) = delete;

    virtual void log(LogLevel level,
                     std::string_view component,
                     std::string_view message) noexcept = 0;

protected:
    ILogger() = default;
};

} // namespace dailycard::pal
