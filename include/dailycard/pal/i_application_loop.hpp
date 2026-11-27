#pragma once

#include <functional>

namespace dailycard::pal {

class IMainThreadDispatcher {
public:
    virtual ~IMainThreadDispatcher() = default;
    IMainThreadDispatcher(const IMainThreadDispatcher&) = delete;
    IMainThreadDispatcher& operator=(const IMainThreadDispatcher&) = delete;

    virtual void postToMain(std::function<void()> task) = 0;
    virtual bool isMainThread() const noexcept = 0;

protected:
    IMainThreadDispatcher() = default;
};

class IApplicationLoop {
public:
    virtual ~IApplicationLoop() = default;
    IApplicationLoop(const IApplicationLoop&) = delete;
    IApplicationLoop& operator=(const IApplicationLoop&) = delete;

    virtual int run() = 0;
    virtual void quit() = 0;
    virtual void setShutdownSignalHandler(std::function<void()> onSignal) = 0;

protected:
    IApplicationLoop() = default;
};

} // namespace dailycard::pal
