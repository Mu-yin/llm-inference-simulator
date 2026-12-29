#pragma once

#include "llm_sim/engine.hpp"
#include <algorithm>
#include <chrono>
#include <thread>

namespace llm_sim {

// Only the worker advances time. The wall clock can also timestamp producers.
class EngineClock {
public:
    virtual ~EngineClock() = default;
    virtual Time now() const = 0;
    virtual void advanceTo(Time target) = 0;
};

class VirtualClock final : public EngineClock {
    Time current_ = 0;
public:
    Time now() const override { return current_; }
    void advanceTo(Time target) override { current_ = std::max(current_, target); }
};

class WallClock final : public EngineClock {
    using Clock = std::chrono::steady_clock;
    const Clock::time_point start_ = Clock::now();
public:
    Time now() const override {
        return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start_).count();
    }
    void advanceTo(Time target) override {
        const auto deadline = start_ + std::chrono::microseconds(target);
        if (deadline > Clock::now()) {
            std::this_thread::sleep_until(deadline);
            while (Clock::now() < deadline) std::this_thread::yield();
        }
    }
};

}  // namespace llm_sim
