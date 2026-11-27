#pragma once

#include "dailycard/common/i_clock.hpp"

namespace dailycard::infra {

class SystemClock final : public IClock {
public:
    SystemClock() = default;
    ~SystemClock() override = default;

    std::chrono::system_clock::time_point now() const override;
    LocalDateTime localNow() const override;
    std::string utcNowIso8601() const override;
};

} // namespace dailycard::infra
