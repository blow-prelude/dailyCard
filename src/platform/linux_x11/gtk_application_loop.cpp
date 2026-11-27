#include "platform/linux_x11/gtk_application_loop.hpp"

#include <atomic>
#include <csignal>
#include <glib-unix.h>
#include <gtk/gtk.h>
#include <mutex>
#include <thread>

namespace dailycard::platform::linux_x11 {

struct GtkApplicationLoop::Impl {
    std::thread::id mainThreadId{std::this_thread::get_id()};
    std::atomic<bool> running{false};
    std::atomic<bool> quitRequested{false};
    std::mutex sigMutex;
    std::function<void()> onShutdownSignal;
    guint sigIntSource{0};
    guint sigTermSource{0};

    struct PostedTask {
        std::function<void()> fn;
    };

    static gboolean executePostedTask(gpointer data) {
        auto* t = static_cast<PostedTask*>(data);
        if (t != nullptr && t->fn) {
            try {
                t->fn();
            } catch (...) {
            }
        }
        return G_SOURCE_REMOVE;
    }

    static void destroyPostedTask(gpointer data) {
        delete static_cast<PostedTask*>(data);
    }

    static gboolean onUnixSignal(gpointer userData) {
        auto* self = static_cast<Impl*>(userData);
        std::function<void()> cb;
        {
            std::lock_guard<std::mutex> lock(self->sigMutex);
            cb = self->onShutdownSignal;
        }
        if (cb) {
            try {
                cb();
            } catch (...) {
            }
        }
        if (self->running.load(std::memory_order_acquire) && gtk_main_level() > 0) {
            gtk_main_quit();
        }
        return G_SOURCE_REMOVE;
    }
};

GtkApplicationLoop::GtkApplicationLoop() : impl_(std::make_unique<Impl>()) {}

GtkApplicationLoop::~GtkApplicationLoop() {
    if (impl_->sigIntSource != 0) {
        g_source_remove(impl_->sigIntSource);
    }
    if (impl_->sigTermSource != 0) {
        g_source_remove(impl_->sigTermSource);
    }
}

VoidResult GtkApplicationLoop::initialize(int& argc, char**& argv) {
    impl_->mainThreadId = std::this_thread::get_id();
    if (!gtk_init_check(&argc, &argv)) {
        return fail(ErrorCode::PlatformError,
                    "GtkApplicationLoop",
                    "gtk_init_check failed (check DISPLAY environment variable)");
    }

    impl_->sigIntSource = g_unix_signal_add(SIGINT, &Impl::onUnixSignal, impl_.get());
    impl_->sigTermSource = g_unix_signal_add(SIGTERM, &Impl::onUnixSignal, impl_.get());
    return VoidResult::ok();
}

void GtkApplicationLoop::postToMain(std::function<void()> task) {
    if (!task) {
        return;
    }
    auto* payload = new Impl::PostedTask{std::move(task)};
    g_idle_add_full(G_PRIORITY_DEFAULT,
                    &Impl::executePostedTask,
                    payload,
                    &Impl::destroyPostedTask);
}

bool GtkApplicationLoop::isMainThread() const noexcept {
    return std::this_thread::get_id() == impl_->mainThreadId;
}

int GtkApplicationLoop::run() {
    if (impl_->quitRequested.load(std::memory_order_acquire)) {
        return 0;
    }
    impl_->running.store(true, std::memory_order_release);
    gtk_main();
    impl_->running.store(false, std::memory_order_release);
    return 0;
}

void GtkApplicationLoop::quit() {
    impl_->quitRequested.store(true, std::memory_order_release);
    if (isMainThread()) {
        if (impl_->running.load(std::memory_order_acquire) && gtk_main_level() > 0) {
            gtk_main_quit();
        }
        return;
    }

    postToMain([this]() {
        if (impl_->running.load(std::memory_order_acquire) && gtk_main_level() > 0) {
            gtk_main_quit();
        }
    });
}

void GtkApplicationLoop::setShutdownSignalHandler(std::function<void()> onSignal) {
    std::lock_guard<std::mutex> lock(impl_->sigMutex);
    impl_->onShutdownSignal = std::move(onSignal);
}

} // namespace dailycard::platform::linux_x11
