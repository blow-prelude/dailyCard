#include "infra/system_clock.hpp"

#include <cstdio>
#include <ctime>

namespace dailycard::infra {

std::chrono::system_clock::time_point SystemClock::now() const {
    return std::chrono::system_clock::now();
}

LocalDateTime SystemClock::localNow() const {
    const auto tp = now();
    const std::time_t raw = std::chrono::system_clock::to_time_t(tp);
    std::tm tmBuf{};
#if defined(_WIN32)
    localtime_s(&tmBuf, &raw);
#else
    localtime_r(&raw, &tmBuf);
#endif
    LocalDateTime out;
    out.year = tmBuf.tm_year + 1900;
    out.month = tmBuf.tm_mon + 1;
    out.day = tmBuf.tm_mday;
    out.hour = tmBuf.tm_hour;
    out.minute = tmBuf.tm_min;
    out.second = tmBuf.tm_sec;
    return out;
}

std::string SystemClock::utcNowIso8601() const {
    const auto tp = now();
    const std::time_t raw = std::chrono::system_clock::to_time_t(tp);
    std::tm tmBuf{};
#if defined(_WIN32)
    gmtime_s(&tmBuf, &raw);
#else
    gmtime_r(&raw, &tmBuf);
#endif
    char buf[80]{};
    std::snprintf(buf,
                  sizeof(buf),
                  "%04d-%02d-%02dT%02d:%02d:%02dZ",
                  tmBuf.tm_year + 1900,
                  tmBuf.tm_mon + 1,
                  tmBuf.tm_mday,
                  tmBuf.tm_hour,
                  tmBuf.tm_min,
                  tmBuf.tm_sec);
    return std::string(buf);
}

} // namespace dailycard::infra
