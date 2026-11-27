#pragma once

#include "dailycard/pal/i_system_env.hpp"
#include <filesystem>
#include <memory>
#include <string>

namespace dailycard::platform::linux_x11 {

class FlockSingleInstanceGuard final : public pal::ISingleInstanceGuard {
public:
    explicit FlockSingleInstanceGuard(std::string instanceName = "dailycard");
    FlockSingleInstanceGuard(std::filesystem::path runtimeDir, std::string instanceName);
    ~FlockSingleInstanceGuard() override;

    Result<bool> tryAcquirePrimaryInstance() override;
    void setSecondaryLaunchCallback(std::function<void()> onActivateRequested) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace dailycard::platform::linux_x11
