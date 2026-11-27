#pragma once

#include "dailycard/pal/i_task_scheduler.hpp"
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

namespace dailycard::infra {

class ThreadPoolScheduler final : public pal::ITaskScheduler {
public:
    explicit ThreadPoolScheduler(std::size_t workerCount = 2);
    ~ThreadPoolScheduler() override;

    void postBackground(std::function<void()> task) override;

    pal::TimerTaskId scheduleAfter(std::chrono::milliseconds delay,
                                   std::function<void()> task) override;

    pal::TimerTaskId scheduleEvery(std::chrono::milliseconds interval,
                                   std::function<void()> task) override;

    void cancelTimer(pal::TimerTaskId id) override;

    void shutdown() override;

private:
    struct TimerEntry {
        pal::TimerTaskId id{0};
        std::chrono::milliseconds interval{0};
        std::chrono::steady_clock::time_point nextDue{};
        bool repeating{false};
        std::function<void()> callback;
    };

    void workerLoop();
    void timerLoop();

    std::mutex mutex_;
    std::condition_variable workCv_;
    std::condition_variable timerCv_;
    bool stopping_{false};
    std::deque<std::function<void()>> workQueue_;
    pal::TimerTaskId nextTimerId_{1};
    std::map<pal::TimerTaskId, TimerEntry> timers_;
    std::vector<std::thread> workers_;
    std::thread timerThread_;
};

} // namespace dailycard::infra
