#pragma once

#include "dailycard/pal/i_application_loop.hpp"
#include "dailycard/pal/i_logger.hpp"
#include "dailycard/pal/i_window_system.hpp"
#include <filesystem>
#include <memory>

namespace dailycard::platform::linux_x11 {

class GtkX11WindowSurface final : public pal::IWindowSurface {
public:
    GtkX11WindowSurface(const pal::WindowCreateSpec& spec,
                        const std::filesystem::path& webUiDistDir,
                        std::shared_ptr<pal::IMainThreadDispatcher> mainDispatcher,
                        std::shared_ptr<pal::ILogger> logger = nullptr);
    ~GtkX11WindowSurface() override;

    void show() override;
    void hide() override;
    void presentAndFocus() override;
    bool isVisible() const override;

    void setPosition(int x, int y) override;
    void moveBy(int dx, int dy) override;
    pal::Rect getBounds() const override;

    void setFocusLostCallback(std::function<void()> onFocusLost) override;
    void setCloseRequestedCallback(std::function<bool()> onCloseRequested) override;

    pal::IWebViewHost& webView() override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class GtkX11WindowManager final : public pal::IWindowManager {
public:
    GtkX11WindowManager(std::filesystem::path webUiDistDir,
                        std::shared_ptr<pal::IMainThreadDispatcher> mainDispatcher,
                        std::shared_ptr<pal::ILogger> logger = nullptr);
    ~GtkX11WindowManager() override = default;

    Result<std::unique_ptr<pal::IWindowSurface>> createSurface(
        const pal::WindowCreateSpec& spec) override;

private:
    std::filesystem::path webUiDistDir_;
    std::shared_ptr<pal::IMainThreadDispatcher> mainDispatcher_;
    std::shared_ptr<pal::ILogger> logger_;
};

} // namespace dailycard::platform::linux_x11
