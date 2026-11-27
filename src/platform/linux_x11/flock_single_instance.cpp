#include "platform/linux_x11/flock_single_instance.hpp"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <glib.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace dailycard::platform::linux_x11 {

struct FlockSingleInstanceGuard::Impl {
    std::filesystem::path lockPath;
    std::filesystem::path sockPath;
    int lockFd{-1};
    int listenFd{-1};
    guint watchSourceId{0};
    GIOChannel* channel{nullptr};
    std::function<void()> onActivate;

    static gboolean onSocketReadable(GIOChannel*, GIOCondition condition, gpointer userData) {
        auto* self = static_cast<Impl*>(userData);
        if ((condition & (G_IO_HUP | G_IO_ERR | G_IO_NVAL)) != 0) {
            return G_SOURCE_CONTINUE;
        }
        const int clientFd = ::accept(self->listenFd, nullptr, nullptr);
        if (clientFd >= 0) {
            char buf[64]{};
            const ssize_t n = ::read(clientFd, buf, sizeof(buf) - 1);
            ::close(clientFd);
            if (n > 0 && std::strstr(buf, "ACTIVATE") != nullptr && self->onActivate) {
                self->onActivate();
            }
        }
        return G_SOURCE_CONTINUE;
    }

    void cleanup() noexcept {
        if (watchSourceId != 0) {
            g_source_remove(watchSourceId);
            watchSourceId = 0;
        }
        if (channel != nullptr) {
            g_io_channel_unref(channel);
            channel = nullptr;
        }
        if (listenFd >= 0) {
            ::close(listenFd);
            listenFd = -1;
            std::error_code ec;
            std::filesystem::remove(sockPath, ec);
        }
        if (lockFd >= 0) {
            ::flock(lockFd, LOCK_UN);
            ::close(lockFd);
            lockFd = -1;
        }
    }
};

namespace {

std::filesystem::path resolveDefaultRuntimeDir() {
    const char* xdgRuntime = std::getenv("XDG_RUNTIME_DIR");
    if (xdgRuntime != nullptr && *xdgRuntime != '\0') {
        return std::filesystem::path(xdgRuntime);
    }
    return std::filesystem::temp_directory_path() /
           ("dailycard-uid-" + std::to_string(::getuid()));
}

void notifyExistingPrimary(const std::filesystem::path& sockPath) noexcept {
    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        return;
    }
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    const std::string p = sockPath.string();
    if (p.size() < sizeof(addr.sun_path)) {
        std::strncpy(addr.sun_path, p.c_str(), sizeof(addr.sun_path) - 1);
        if (::connect(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0) {
            constexpr const char kMsg[] = "ACTIVATE\n";
            (void)::write(fd, kMsg, sizeof(kMsg) - 1);
        }
    }
    ::close(fd);
}

} // namespace

FlockSingleInstanceGuard::FlockSingleInstanceGuard(std::string instanceName)
    : FlockSingleInstanceGuard(resolveDefaultRuntimeDir(), std::move(instanceName)) {}

FlockSingleInstanceGuard::FlockSingleInstanceGuard(std::filesystem::path runtimeDir,
                                                   std::string instanceName)
    : impl_(std::make_unique<Impl>()) {
    std::error_code ec;
    std::filesystem::create_directories(runtimeDir, ec);
    impl_->lockPath = runtimeDir / (instanceName + ".lock");
    impl_->sockPath = runtimeDir / (instanceName + ".sock");
}

FlockSingleInstanceGuard::~FlockSingleInstanceGuard() {
    if (impl_ != nullptr) {
        impl_->cleanup();
    }
}

Result<bool> FlockSingleInstanceGuard::tryAcquirePrimaryInstance() {
    if (impl_->lockFd >= 0) {
        return true;
    }

    const int fd = ::open(impl_->lockPath.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (fd < 0) {
        return fail(ErrorCode::PlatformError,
                    "FlockSingleInstanceGuard",
                    std::string("Failed opening lock file: ") + std::strerror(errno),
                    errno);
    }

    if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
        const int err = errno;
        ::close(fd);
        if (err == EWOULDBLOCK || err == EAGAIN) {
            notifyExistingPrimary(impl_->sockPath);
            return false;
        }
        return fail(ErrorCode::PlatformError,
                    "FlockSingleInstanceGuard",
                    std::string("flock failed: ") + std::strerror(err),
                    err);
    }

    impl_->lockFd = fd;

    // Setup optional wakeup Unix Domain Socket
    const std::string sp = impl_->sockPath.string();
    if (sp.size() < sizeof(sockaddr_un::sun_path)) {
        std::error_code ec;
        std::filesystem::remove(impl_->sockPath, ec);

        const int sfd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (sfd >= 0) {
            sockaddr_un addr{};
            addr.sun_family = AF_UNIX;
            std::strncpy(addr.sun_path, sp.c_str(), sizeof(addr.sun_path) - 1);
            if (::bind(sfd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0 &&
                ::listen(sfd, 4) == 0) {
                impl_->listenFd = sfd;
                impl_->channel = g_io_channel_unix_new(sfd);
                impl_->watchSourceId = g_io_add_watch(
                    impl_->channel,
                    static_cast<GIOCondition>(G_IO_IN | G_IO_HUP | G_IO_ERR),
                    &Impl::onSocketReadable,
                    impl_.get());
            } else {
                ::close(sfd);
            }
        }
    }

    return true;
}

void FlockSingleInstanceGuard::setSecondaryLaunchCallback(
    std::function<void()> onActivateRequested) {
    impl_->onActivate = std::move(onActivateRequested);
}

} // namespace dailycard::platform::linux_x11
