#pragma once

#include "dailycard/common/result.hpp"
#include "dailycard/pal/i_application_loop.hpp"
#include <memory>

namespace dailycard::platform::linux_x11 {

class GtkApplicationLoop final : public pal::IApplicationLoop,
                                 public pal::IMainThreadDispatcher {
public:
    GtkApplicationLoop();
    ~GtkApplicationLoop() override;

    VoidResult initialize(int& argc, char**& argv);

    // IMainThreadDispatcher
    void postToMain(std::function<void()> task) override;
    bool isMainThread() const noexcept override;

    // IApplicationLoop
    int run() override;
    void quit() override;
    void setShutdownSignalHandler(std::function<void()> onSignal) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace dailycard::platform::linux_x11
