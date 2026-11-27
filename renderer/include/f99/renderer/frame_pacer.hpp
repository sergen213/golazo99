#pragma once
// Frame limiter for the presentation loops: wait() returns at evenly spaced deadlines of 1/fps.
// Sleeps until shortly before the deadline, then spins (Linux sleep granularity is ~50-100 us, but a
// loaded machine can oversleep by a millisecond). Falling more than one period behind resynchronises
// instead of bursting frames to catch up. fps <= 0 disables it.
#include <chrono>
#include <thread>

namespace f99::render {

class FramePacer {
public:
    using Clock = std::chrono::steady_clock;
    explicit FramePacer(double fps = 0) { setFps(fps); }
    void setFps(double fps) {
        period_ = fps > 0 ? std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / fps)) : Clock::duration::zero();
        next_ = Clock::now() + period_;
    }
    [[nodiscard]] bool enabled() const { return period_ != Clock::duration::zero(); }
    void wait() {
        if (!enabled()) return;
        constexpr auto kSpin = std::chrono::microseconds(1500);
        if (const auto now = Clock::now(); next_ - now > kSpin) std::this_thread::sleep_until(next_ - kSpin);
        while (Clock::now() < next_) std::this_thread::yield();
        const auto now = Clock::now();
        next_ += period_;
        if (now - next_ > period_) next_ = now + period_; // stalled (load, minimised): do not catch up
    }

private:
    Clock::duration period_{};
    Clock::time_point next_{};
};

} // namespace f99::render
