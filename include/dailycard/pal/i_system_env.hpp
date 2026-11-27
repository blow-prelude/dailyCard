#pragma once

#include "dailycard/common/result.hpp"
#include <filesystem>
#include <functional>
#include <string>

namespace dailycard::pal {

class IPlatformPaths {
public:
    virtual ~IPlatformPaths() = default;
    IPlatformPaths(const IPlatformPaths&) = delete;
    IPlatformPaths& operator=(const IPlatformPaths&) = delete;

    virtual std::filesystem::path configDir() const = 0;
    virtual std::filesystem::path dataDir() const = 0;
    virtual std::filesystem::path cacheDir() const = 0;
    virtual std::filesystem::path resourceDir() const = 0;
    virtual VoidResult ensureDirectoriesExist() const = 0;

protected:
    IPlatformPaths() = default;
};

class ISingleInstanceGuard {
public:
    virtual ~ISingleInstanceGuard() = default;
    ISingleInstanceGuard(const ISingleInstanceGuard&) = delete;
    ISingleInstanceGuard& operator=(const ISingleInstanceGuard&) = delete;

    virtual Result<bool> tryAcquirePrimaryInstance() = 0;
    virtual void setSecondaryLaunchCallback(std::function<void()> onActivateRequested) = 0;

protected:
    ISingleInstanceGuard() = default;
};

class ISecretObfuscator {
public:
    virtual ~ISecretObfuscator() = default;
    ISecretObfuscator(const ISecretObfuscator&) = delete;
    ISecretObfuscator& operator=(const ISecretObfuscator&) = delete;

    virtual Result<std::string> protect(const std::string& plainText) const = 0;
    virtual Result<std::string> unprotect(const std::string& cipherText) const = 0;

protected:
    ISecretObfuscator() = default;
};

} // namespace dailycard::pal
