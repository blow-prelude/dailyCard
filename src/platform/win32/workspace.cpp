#include "desktop.hpp"
#include "native.hpp"

#include <wincrypt.h>
#include <vector>

namespace dailycard::platform::win32 {
namespace fs = std::filesystem;

WorkspacePaths::WorkspacePaths() : WorkspacePaths(DAILYCARD_WORKSPACE) {}
WorkspacePaths::WorkspacePaths(fs::path workspace) : root_(std::move(workspace)) {}

fs::path WorkspacePaths::configDir() const { return root_ / ".dailycard/config"; }
fs::path WorkspacePaths::dataDir() const { return root_ / ".dailycard/data"; }
fs::path WorkspacePaths::cacheDir() const { return root_ / ".dailycard/cache"; }
fs::path WorkspacePaths::resourceDir() const { return root_ / "resources"; }
fs::path WorkspacePaths::webUiDistDir() const { return root_ / "web-ui/dist"; }
fs::path WorkspacePaths::webViewProfileDir() const { return cacheDir() / "webview2"; }

VoidResult WorkspacePaths::ensureDirectoriesExist() const {
    std::error_code ec;
    const auto realRoot = fs::canonical(root_, ec);
    if (ec || !root_.is_absolute() || _wcsicmp(realRoot.root_name().c_str(), L"C:") == 0 ||
        _wcsicmp(root_.root_name().c_str(), L"C:") == 0) {
        return fail(ErrorCode::StorageIoError, "WorkspacePaths",
                    "请在 C 盘以外的有效工作区内构建并运行 DailyCard。");
    }

    // Check each parent before creating children. Never follow a junction into AppData.
    for (const auto& dir : {root_ / ".dailycard", configDir(), dataDir(), cacheDir(),
                            cacheDir() / "logs", cacheDir() / "tmp", webViewProfileDir()}) {
        fs::create_directory(dir, ec);
        const DWORD attributes = GetFileAttributesW(dir.c_str());
        if (ec || attributes == INVALID_FILE_ATTRIBUTES ||
            (attributes & FILE_ATTRIBUTE_REPARSE_POINT) || !(attributes & FILE_ATTRIBUTE_DIRECTORY)) {
            return fail(ErrorCode::StorageIoError, "WorkspacePaths",
                        "无法使用工作区目录，目录必须可写且不能是链接或联接点：" + dir.u8string());
        }
    }
    return VoidResult::ok();
}

VoidResult WorkspacePaths::configureProcess() const {
    const auto temp = cacheDir() / "tmp";
    const auto profile = webViewProfileDir();
    // Only change the app process and its children, never the user's environment.
    if (!SetEnvironmentVariableW(L"TEMP", temp.c_str()) ||
        !SetEnvironmentVariableW(L"TMP", temp.c_str()) ||
        !SetEnvironmentVariableW(L"WEBVIEW2_USER_DATA_FOLDER", profile.c_str()) ||
        !SetEnvironmentVariableW(L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS",
                                 L"--disable-background-networking --disable-breakpad") ||
        !SetCurrentDirectoryW(root_.c_str())) {
        return fail(ErrorCode::PlatformError, "WorkspacePaths",
                    "无法将运行环境限定在工作区。", GetLastError());
    }
    return VoidResult::ok();
}

namespace {
constexpr char prefix[] = "dpapi:";
constexpr DWORD base64 = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;

Unexpected secretError() {
    return fail(ErrorCode::StorageIoError, "WindowsSecrets",
                "无法使用当前 Windows 用户的 DPAPI 保护或读取 API Key。", GetLastError());
}
} // namespace

Result<std::string> WindowsSecrets::protect(const std::string& text) const {
    if (text.empty()) return std::string{};
    DATA_BLOB input{static_cast<DWORD>(text.size()),
                    reinterpret_cast<BYTE*>(const_cast<char*>(text.data()))};
    DATA_BLOB encrypted{};
    if (!CryptProtectData(&input, L"DailyCard", nullptr, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &encrypted)) {
        return secretError();
    }
    std::unique_ptr<BYTE, decltype(&LocalFree)> buffer(encrypted.pbData, LocalFree);
    DWORD length = 0;
    if (!CryptBinaryToStringA(buffer.get(), encrypted.cbData, base64, nullptr, &length)) {
        return secretError();
    }
    std::string encoded(length, '\0');
    if (!CryptBinaryToStringA(buffer.get(), encrypted.cbData, base64, encoded.data(), &length)) {
        return secretError();
    }
    encoded.resize(length);
    return prefix + encoded;
}

Result<std::string> WindowsSecrets::unprotect(const std::string& text) const {
    if (text.empty()) return std::string{};
    if (text.rfind(prefix, 0) != 0) {
        return fail(ErrorCode::StorageIoError, "WindowsSecrets", "无法识别 API Key 存储格式。");
    }
    std::vector<BYTE> bytes(text.size());
    DWORD size = static_cast<DWORD>(bytes.size());
    if (!CryptStringToBinaryA(text.c_str() + sizeof(prefix) - 1, 0, CRYPT_STRING_BASE64,
                              bytes.data(), &size, nullptr, nullptr)) {
        return secretError();
    }
    DATA_BLOB encrypted{size, bytes.data()};
    DATA_BLOB plain{};
    if (!CryptUnprotectData(&encrypted, nullptr, nullptr, nullptr, nullptr,
                            CRYPTPROTECT_UI_FORBIDDEN, &plain)) {
        return secretError();
    }
    std::unique_ptr<BYTE, decltype(&LocalFree)> buffer(plain.pbData, LocalFree);
    std::string result(reinterpret_cast<char*>(buffer.get()), plain.cbData);
    SecureZeroMemory(buffer.get(), plain.cbData);
    return result;
}

void reportStartupError(const std::string& message) {
    MessageBoxW(nullptr, wide(message).c_str(), L"DailyCard", MB_OK | MB_ICONERROR);
}

} // namespace dailycard::platform::win32
