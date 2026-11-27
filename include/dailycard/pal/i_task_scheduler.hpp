#pragma once

#include <chrono>
#include <cstdint>
#include <functional>

namespace dailycard::pal {

using TimerTaskId = std::uint64_t;

class ITaskScheduler {
public:
    virtual ~ITaskScheduler() = default;
    ITaskScheduler(const ITaskScheduler&) = delete;
    ITaskScheduler& operator=(const ITaskScheduler&) = delete;

    virtual void postBackground(std::function<void()> task) = 0;

    virtual TimerTaskId scheduleAfter(std::chrono::milliseconds delay,
                                      std::function<void()> task) = 0;

    virtual TimerTaskId scheduleEvery(std::chrono::milliseconds interval,
                                      std::function<void()> task) = 0;

    virtual void cancelTimer(TimerTaskId id) = 0;

    virtual void shutdown() = 0;

protected:
    ITaskScheduler() = default;
};

} // namespace dailycard::pal
