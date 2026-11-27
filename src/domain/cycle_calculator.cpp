#include "domain/cycle_calculator.hpp"

#include <cctype>
#include <cstdio>

namespace dailycard::domain {

Result<std::pair<int, int>> CycleCalculator::parseResetTime(std::string_view hhmm) {
    if (hhmm.size() != 5U || hhmm[2] != ':') {
        return fail(ErrorCode::InvalidArgument,
                    "CycleCalculator",
                    "dailyResetTime must follow exact HH:mm format");
    }
    const bool digitsOk = std::isdigit(static_cast<unsigned char>(hhmm[0])) != 0 &&
                          std::isdigit(static_cast<unsigned char>(hhmm[1])) != 0 &&
                          std::isdigit(static_cast<unsigned char>(hhmm[3])) != 0 &&
                          std::isdigit(static_cast<unsigned char>(hhmm[4])) != 0;
    if (!digitsOk) {
        return fail(ErrorCode::InvalidArgument,
                    "CycleCalculator",
                    "dailyResetTime contains non-digit characters");
    }

    const int hour = (hhmm[0] - '0') * 10 + (hhmm[1] - '0');
    const int minute = (hhmm[3] - '0') * 10 + (hhmm[4] - '0');
    if (hour < 0 || hour > 23 || minute < 0 || minute > 59) {
        return fail(ErrorCode::InvalidArgument,
                    "CycleCalculator",
                    "dailyResetTime hour/minute out of valid range");
    }
    return std::make_pair(hour, minute);
}

bool CycleCalculator::isLeapYear(int year) noexcept {
    return (year % 4 == 0) && ((year % 100 != 0) || (year % 400 == 0));
}

int CycleCalculator::daysInMonth(int year, int month) noexcept {
    switch (month) {
        case 1:
        case 3:
        case 5:
        case 7:
        case 8:
        case 10:
        case 12:
            return 31;
        case 4:
        case 6:
        case 9:
        case 11:
            return 30;
        case 2:
            return isLeapYear(year) ? 29 : 28;
        default:
            return 30;
    }
}

std::string CycleCalculator::computeAnchorCycleId(const LocalDateTime& localNow,
                                                  int resetHour,
                                                  int resetMinute) {
    int year = localNow.year;
    int month = localNow.month;
    int day = localNow.day;

    const int nowMinutes = localNow.hour * 60 + localNow.minute;
    const int resetMinutes = resetHour * 60 + resetMinute;
    if (nowMinutes < resetMinutes) {
        --day;
        if (day < 1) {
            --month;
            if (month < 1) {
                month = 12;
                --year;
            }
            day = daysInMonth(year, month);
        }
    }

    char buf[64]{};
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d", year, month, day);
    return std::string(buf);
}

Result<std::string> CycleCalculator::computeAnchorCycleId(const LocalDateTime& localNow,
                                                          std::string_view resetTimeHhMm) {
    auto parsed = parseResetTime(resetTimeHhMm);
    if (!parsed) {
        return Unexpected(parsed.error());
    }
    return computeAnchorCycleId(localNow, parsed->first, parsed->second);
}

std::string CycleCalculator::resolveEffectiveCycleId(
    const std::string& candidateCycleId,
    const std::optional<std::string>& latestCheckedCycleId) {
    if (latestCheckedCycleId.has_value() && !latestCheckedCycleId->empty() &&
        candidateCycleId < *latestCheckedCycleId) {
        return *latestCheckedCycleId;
    }
    return candidateCycleId;
}

} // namespace dailycard::domain
