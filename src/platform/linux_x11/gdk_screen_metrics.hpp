#pragma once

#include "dailycard/pal/i_screen_metrics.hpp"

namespace dailycard::platform::linux_x11 {

class GdkScreenMetrics final : public pal::IScreenMetrics {
public:
    GdkScreenMetrics() = default;
    ~GdkScreenMetrics() override = default;

    pal::Rect getPrimaryWorkArea() const override;
    pal::Rect getWorkAreaAtPoint(int x, int y) const override;
    double getScaleFactor() const override;
};

} // namespace dailycard::platform::linux_x11
