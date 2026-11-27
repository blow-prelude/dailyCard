#include "platform/linux_x11/xdg_platform_paths.hpp"

#include <cstdlib>
#include <string>
#include <unistd.h>
#include <vector>

namespace dailycard::platform::linux_x11 {

namespace {

std::filesystem::path getEnvPath(const char* name) {
    const char* v = std::getenv(name);
    if (v == nullptr || *v == '\0') {
        return {};
    }
    return std::filesystem::path(v);
}

std::filesystem::path getHomeDir() {
    auto h = getEnvPath("HOME");
    if (!h.empty()) {
        return h;
    }
    return std::filesystem::temp_directory_path();
}

std::filesystem::path getExecutableDir() {
    char buf[4096]{};
    const ssize_t len = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (len > 0) {
        buf[len] = '\0';
        return std::filesystem::path(buf).parent_path();
    }
    return std::filesystem::current_path();
}

} // namespace

XdgPlatformPaths::XdgPlatformPaths() {
    const auto home = getHomeDir();

    const auto xdgConfig = getEnvPath("XDG_CONFIG_HOME");
    configDir_ = (xdgConfig.empty() ? (home / ".config") : xdgConfig) / "dailyCard";

    const auto xdgData = getEnvPath("XDG_DATA_HOME");
    dataDir_ = (xdgData.empty() ? (home / ".local" / "share") : xdgData) / "dailyCard";

    const auto xdgCache = getEnvPath("XDG_CACHE_HOME");
    cacheDir_ = (xdgCache.empty() ? (home / ".cache") : xdgCache) / "dailyCard";

    const auto exeDir = getExecutableDir();

    // Probe resourceDir candidates
    std::vector<std::filesystem::path> resCandidates;
    if (auto envRes = getEnvPath("DAILYCARD_RESOURCE_DIR"); !envRes.empty()) {
        resCandidates.push_back(envRes);
    }
    resCandidates.push_back(exeDir / ".." / "share" / "dailyCard" / "resources");
    resCandidates.push_back(exeDir / "resources");
#ifdef DAILYCARD_SOURCE_RESOURCE_DIR
    resCandidates.emplace_back(DAILYCARD_SOURCE_RESOURCE_DIR);
#endif

    for (const auto& c : resCandidates) {
        std::error_code ec;
        if (std::filesystem::exists(c / "seed_cards.json", ec) && !ec) {
            resourceDir_ = std::filesystem::weakly_canonical(c, ec);
            break;
        }
    }
    if (resourceDir_.empty() && !resCandidates.empty()) {
        resourceDir_ = resCandidates.back();
    }

    // Probe web-ui/dist candidates
    std::vector<std::filesystem::path> webCandidates;
    if (auto envWeb = getEnvPath("DAILYCARD_WEBUI_DIST_DIR"); !envWeb.empty()) {
        webCandidates.push_back(envWeb);
    }
    webCandidates.push_back(resourceDir_ / "web-ui");
    webCandidates.push_back(exeDir / ".." / "share" / "dailyCard" / "web-ui");
    webCandidates.push_back(exeDir / ".." / "web-ui" / "dist");
#ifdef DAILYCARD_SOURCE_WEBUI_DIST_DIR
    webCandidates.emplace_back(DAILYCARD_SOURCE_WEBUI_DIST_DIR);
#endif

    for (const auto& wc : webCandidates) {
        std::error_code ec;
        if (std::filesystem::exists(wc / "index.html", ec) && !ec) {
            webUiDistDir_ = std::filesystem::weakly_canonical(wc, ec);
            break;
        }
    }
    if (webUiDistDir_.empty() && !webCandidates.empty()) {
        webUiDistDir_ = webCandidates.back();
    }
}

std::filesystem::path XdgPlatformPaths::configDir() const { return configDir_; }
std::filesystem::path XdgPlatformPaths::dataDir() const { return dataDir_; }
std::filesystem::path XdgPlatformPaths::cacheDir() const { return cacheDir_; }
std::filesystem::path XdgPlatformPaths::resourceDir() const { return resourceDir_; }
std::filesystem::path XdgPlatformPaths::webUiDistDir() const { return webUiDistDir_; }

VoidResult XdgPlatformPaths::ensureDirectoriesExist() const {
    for (const auto& dir : {configDir_, dataDir_, cacheDir_}) {
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        if (ec) {
            return fail(ErrorCode::StorageIoError,
                        "XdgPlatformPaths",
                        "Failed to create directory '" + dir.string() + "': " + ec.message());
        }
    }
    return VoidResult::ok();
}

} // namespace dailycard::platform::linux_x11
