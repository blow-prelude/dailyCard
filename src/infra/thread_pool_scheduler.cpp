#include "infra/thread_pool_scheduler.hpp"

#include <algorithm>
#include <utility>

namespace dailycard::infra {

ThreadPoolScheduler::ThreadPoolScheduler(std::size_t workerCount) {
    const std::size_t count = std::max<std::size_t>(1, workerCount);
    workers_.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        workers_.emplace_back(&ThreadPoolScheduler::workerLoop, this);
    }
    timerThread_ = std::thread(&ThreadPoolScheduler::timerLoop, this);
}

ThreadPoolScheduler::~ThreadPoolScheduler() {
    shutdown();
}

void ThreadPoolScheduler::postBackground(std::function<void()> task) {
    if (!task) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_) {
            return;
        }
        workQueue_.push_back(std::move(task));
    }
    workCv_.notify_one();
}

pal::TimerTaskId ThreadPoolScheduler::scheduleAfter(std::chrono::milliseconds delay,
                                                    std::function<void()> task) {
    if (!task) {
        return 0;
    }
    const auto clamped =
        delay.count() < 0 ? std::chrono::milliseconds{0} : delay;
    pal::TimerTaskId id = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_) {
            return 0;
        }
        id = nextTimerId_++;
        TimerEntry entry;
        entry.id = id;
        entry.interval = clamped;
        entry.nextDue = std::chrono::steady_clock::now() + clamped;
        entry.repeating = false;
        entry.callback = std::move(task);
        timers_.emplace(id, std::move(entry));
    }
    timerCv_.notify_one();
    return id;
}

pal::TimerTaskId ThreadPoolScheduler::scheduleEvery(std::chrono::milliseconds interval,
                                                    std::function<void()> task) {
    if (!task) {
        return 0;
    }
    const auto clamped =
        interval.count() <= 0 ? std::chrono::milliseconds{1} : interval;
    pal::TimerTaskId id = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_) {
            return 0;
        }
        id = nextTimerId_++;
        TimerEntry entry;
        entry.id = id;
        entry.interval = clamped;
        entry.nextDue = std::chrono::steady_clock::now() + clamped;
        entry.repeating = true;
        entry.callback = std::move(task);
        timers_.emplace(id, std::move(entry));
    }
    timerCv_.notify_one();
    return id;
}

void ThreadPoolScheduler::cancelTimer(pal::TimerTaskId id) {
    if (id == 0) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        timers_.erase(id);
    }
    timerCv_.notify_one();
}

void ThreadPoolScheduler::shutdown() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_) {
            return;
        }
        stopping_ = true;
        timers_.clear();
    }
    workCv_.notify_all();
    timerCv_.notify_all();

    if (timerThread_.joinable()) {
        timerThread_.join();
    }
    for (auto& worker : workers_) {
        if (worker.joinable()) {
            worker.join();
        }
    }
}

void ThreadPoolScheduler::workerLoop() {
    while (true) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            workCv_.wait(lock, [this]() { return stopping_ || !workQueue_.empty(); });
            if (stopping_ && workQueue_.empty()) {
                return;
            }
            task = std::move(workQueue_.front());
            workQueue_.pop_front();
        }
        try {
            task();
        } catch (...) {
            // Boundary safety: background thread tasks must never crash the process.
        }
    }
}

void ThreadPoolScheduler::timerLoop() {
    std::unique_lock<std::mutex> lock(mutex_);
    while (!stopping_) {
        if (timers_.empty()) {
            timerCv_.wait(lock, [this]() { return stopping_ || !timers_.empty(); });
            continue;
        }

        auto earliestIt = timers_.begin();
        for (auto it = timers_.begin(); it != timers_.end(); ++it) {
            if (it->second.nextDue < earliestIt->second.nextDue) {
                earliestIt = it;
            }
        }

        const auto now = std::chrono::steady_clock::now();
        if (now < earliestIt->second.nextDue) {
            const auto wakeTime = earliestIt->second.nextDue;
            timerCv_.wait_until(lock, wakeTime);
            continue;
        }

        auto cb = earliestIt->second.callback;
        if (earliestIt->second.repeating) {
            earliestIt->second.nextDue = now + earliestIt->second.interval;
        } else {
            timers_.erase(earliestIt);
        }

        if (!stopping_ && cb) {
            workQueue_.push_back(std::move(cb));
            workCv_.notify_one();
        }
    }
}

} // namespace dailycard::infra
