#pragma once

#include "dailycard/pal/i_application_loop.hpp"
#include "dailycard/pal/i_logger.hpp"
#include "dailycard/pal/i_system_env.hpp"
#include "dailycard/pal/i_system_tray.hpp"
#include "dailycard/pal/i_window_system.hpp"

namespace dailycard::platform::win32 {

class WorkspacePaths final : public pal::IPlatformPaths {
public:
    WorkspacePaths();
    explicit WorkspacePaths(std::filesystem::path workspace);
    std::filesystem::path configDir() const override;
    std::filesystem::path dataDir() const override;
    std::filesystem::path cacheDir() const override;
    std::filesystem::path resourceDir() const override;
    std::filesystem::path webUiDistDir() const;
    std::filesystem::path webViewProfileDir() const;
    VoidResult ensureDirectoriesExist() const override;
    VoidResult configureProcess() const;

private:
    std::filesystem::path root_;
};

class WindowsSecrets final : public pal::ISecretObfuscator {
public:
    Result<std::string> protect(const std::string& plainText) const override;
    Result<std::string> unprotect(const std::string& cipherText) const override;
};

// The hidden dispatch window also receives activation from a second launch.
class ApplicationLoop final : public pal::IApplicationLoop,
                              public pal::IMainThreadDispatcher,
                              public pal::ISingleInstanceGuard {
public:
    ApplicationLoop();
    ~ApplicationLoop() override;
    VoidResult initialize(int& argc, char**& argv);
    Result<bool> tryAcquirePrimaryInstance() override;
    void setSecondaryLaunchCallback(std::function<void()> onActivateRequested) override;
    void postToMain(std::function<void()> task) override;
    bool isMainThread() const noexcept override;
    int run() override;
    void quit() override;
    void setShutdownSignalHandler(std::function<void()> onSignal) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class ScreenMetrics final : public pal::IScreenMetrics {
public:
    pal::Rect getPrimaryWorkArea() const override;
    pal::Rect getWorkAreaAtPoint(int x, int y) const override;
    double getScaleFactor() const override;
};

class SystemTray final : public pal::ISystemTray {
public:
    SystemTray();
    ~SystemTray() override;
    VoidResult initialize(pal::TrayIconState initialState, const std::string& tooltip) override;
    void setIconState(pal::TrayIconState state) override;
    void setMenu(const std::vector<pal::TrayMenuItem>& items) override;
    void setMenuActionCallback(std::function<void(const std::string&)> callback) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class WindowManager final : public pal::IWindowManager {
public:
    WindowManager(std::filesystem::path webRoot,
                  std::filesystem::path profile,
                  std::shared_ptr<pal::IMainThreadDispatcher> dispatcher,
                  std::shared_ptr<pal::ILogger> logger);
    Result<std::unique_ptr<pal::IWindowSurface>> createSurface(
        const pal::WindowCreateSpec& spec) override;

private:
    std::filesystem::path webRoot_;
    std::filesystem::path profile_;
    std::shared_ptr<pal::IMainThreadDispatcher> dispatcher_;
    std::shared_ptr<pal::ILogger> logger_;
};

void reportStartupError(const std::string& message);

} // namespace dailycard::platform::win32
