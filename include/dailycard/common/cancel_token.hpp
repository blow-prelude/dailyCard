#pragma once

#include <atomic>
#include <memory>
#include <vector>

namespace dailycard {

class CancelToken {
public:
    CancelToken() = default;

    explicit CancelToken(std::shared_ptr<const std::atomic<bool>> flag) noexcept {
        if (flag != nullptr) {
            flags_.push_back(std::move(flag));
        }
    }

    static CancelToken combine(const CancelToken& a, const CancelToken& b) {
        CancelToken out;
        out.flags_ = a.flags_;
        out.flags_.insert(out.flags_.end(), b.flags_.begin(), b.flags_.end());
        return out;
    }

    bool isCancelled() const noexcept {
        for (const auto& flag : flags_) {
            if (flag != nullptr && flag->load(std::memory_order_acquire)) {
                return true;
            }
        }
        return false;
    }

private:
    std::vector<std::shared_ptr<const std::atomic<bool>>> flags_;
};

class CancelSource {
public:
    CancelSource() : flag_(std::make_shared<std::atomic<bool>>(false)) {}

    CancelToken token() const noexcept { return CancelToken{flag_}; }
    void cancel() noexcept { flag_->store(true, std::memory_order_release); }
    bool isCancelled() const noexcept { return flag_->load(std::memory_order_acquire); }

private:
    std::shared_ptr<std::atomic<bool>> flag_;
};

} // namespace dailycard
