#pragma once

namespace dailycard::pal {

struct Rect {
    int x{0};
    int y{0};
    int width{0};
    int height{0};

    int right() const noexcept { return x + width; }
    int bottom() const noexcept { return y + height; }
};

class IScreenMetrics {
public:
    virtual ~IScreenMetrics() = default;
    IScreenMetrics(const IScreenMetrics&) = delete;
    IScreenMetrics& operator=(const IScreenMetrics&) = delete;

    virtual Rect getPrimaryWorkArea() const = 0;
    virtual Rect getWorkAreaAtPoint(int x, int y) const = 0;
    virtual double getScaleFactor() const = 0;

protected:
    IScreenMetrics() = default;
};

} // namespace dailycard::pal
