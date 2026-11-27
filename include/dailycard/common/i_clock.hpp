#pragma once

#include <chrono>
#include <string>

namespace dailycard {

struct LocalDateTime {
    int year{2026};
    int month{1};   // 1..12
    int day{1};     // 1..31
    int hour{0};    // 0..23
    int minute{0};  // 0..59
    int second{0};  // 0..59
};

class IClock {
public:
    virtual ~IClock() = default;
    IClock(const IClock&) = delete;
    IClock& operator=(const IClock&) = delete;

    virtual std::chrono::system_clock::time_point now() const = 0;
    virtual LocalDateTime localNow() const = 0;
    virtual std::string utcNowIso8601() const = 0;

protected:
    IClock() = default;
};

} // namespace dailycard
