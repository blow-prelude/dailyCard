#include "platform/linux_x11/gdk_screen_metrics.hpp"

#include <gdk/gdk.h>

namespace dailycard::platform::linux_x11 {

namespace {

GdkMonitor* getFallbackPrimaryMonitor(GdkDisplay* display) {
    if (display == nullptr) {
        return nullptr;
    }
    GdkMonitor* mon = gdk_display_get_primary_monitor(display);
    if (mon == nullptr && gdk_display_get_n_monitors(display) > 0) {
        mon = gdk_display_get_monitor(display, 0);
    }
    return mon;
}

pal::Rect gdkMonitorToWorkArea(GdkMonitor* monitor) {
    if (monitor == nullptr) {
        return pal::Rect{0, 0, 1920, 1080};
    }
    GdkRectangle area{};
    gdk_monitor_get_workarea(monitor, &area);
    if (area.width <= 0 || area.height <= 0) {
        gdk_monitor_get_geometry(monitor, &area);
    }
    return pal::Rect{area.x, area.y, area.width, area.height};
}

} // namespace

pal::Rect GdkScreenMetrics::getPrimaryWorkArea() const {
    GdkDisplay* display = gdk_display_get_default();
    return gdkMonitorToWorkArea(getFallbackPrimaryMonitor(display));
}

pal::Rect GdkScreenMetrics::getWorkAreaAtPoint(int x, int y) const {
    GdkDisplay* display = gdk_display_get_default();
    if (display == nullptr) {
        return pal::Rect{0, 0, 1920, 1080};
    }
    GdkMonitor* mon = gdk_display_get_monitor_at_point(display, x, y);
    if (mon == nullptr) {
        mon = getFallbackPrimaryMonitor(display);
    }
    return gdkMonitorToWorkArea(mon);
}

double GdkScreenMetrics::getScaleFactor() const {
    GdkDisplay* display = gdk_display_get_default();
    GdkMonitor* mon = getFallbackPrimaryMonitor(display);
    if (mon == nullptr) {
        return 1.0;
    }
    const int scale = gdk_monitor_get_scale_factor(mon);
    return scale > 0 ? static_cast<double>(scale) : 1.0;
}

} // namespace dailycard::platform::linux_x11
