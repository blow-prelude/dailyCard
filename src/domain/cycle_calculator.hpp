#pragma once

#include "dailycard/common/i_clock.hpp"
#include "dailycard/common/result.hpp"
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace dailycard::domain {

class CycleCalculator {
public:
    static Result<std::pair<int, int>> parseResetTime(std::string_view hhmm);

    static bool isLeapYear(int year) noexcept;
    static int daysInMonth(int year, int month) noexcept;

    // Computes anchor cycle date string "YYYY-MM-DD" from wall-clock local time and reset HH:mm.
    static std::string computeAnchorCycleId(const LocalDateTime& localNow,
                                            int resetHour,
                                            int resetMinute);

    static Result<std::string> computeAnchorCycleId(const LocalDateTime& localNow,
                                                    std::string_view resetTimeHhMm);

    // Ensures an already checked-in anchor day never regresses if the user moves reset time later.
    static std::string resolveEffectiveCycleId(
        const std::string& candidateCycleId,
        const std::optional<std::string>& latestCheckedCycleId);
};

} // namespace dailycard::domain
