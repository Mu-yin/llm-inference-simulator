#include "llm_sim/engine.hpp"
#include "llm_sim/clock.hpp"
#include "llm_sim/scheduler.hpp"

#include <stdexcept>
#include <utility>

namespace llm_sim {
namespace {
const BatchingPolicy& batching_for(Policy policy) {
    static const FcfsPolicy fcfs;
    static const StaticPolicy fixed;
    static const ContinuousPolicy continuous;
    switch (policy) {
        case Policy::fcfs: return fcfs;
        case Policy::static_batch: return fixed;
        case Policy::continuous: return continuous;
    }
    throw std::invalid_argument("unknown batching policy");
}
}  // namespace

Engine::~Engine() {
    close();
    if (worker_.joinable()) worker_.join();
}

std::uint64_t Engine::submit(Request request, Prepare prepare) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (failure_) std::rethrow_exception(failure_);
    if (closed_) throw std::logic_error("engine closed");
    const bool wall = mode_ == ClockMode::wall;
    if (wall) {
        if (outstanding_ >= capacity_) throw std::runtime_error("service full");
        if (!request.max_output_tokens && scheduling_.model_stop)
            throw std::invalid_argument("model stop requires an output limit");
        request.arrival_us = 0;
    } else if (request.arrival_us < (horizon_ >= 0 ? horizon_ : running_ ? boundary_ : 0)) {
        throw std::invalid_argument("arrival precedes the committed virtual time");
    }
    request = validated(request);
    if (wall) request.arrival_us = clock_->now();
    const auto id = next_id_;
    pending_.push_back({id, request, std::move(prepare)});
    ++next_id_;
    if (wall) ++outstanding_;
    lock.unlock();
    ready_.notify_one();
    return id;
}

Run Engine::run(Policy policy, bool trace, QuboSnapshot* snapshot) {
    const auto selector = make_admission(scheduling_.admission);
    return run(batching_for(policy), *selector, trace, snapshot);
}

Run Engine::run(const BatchingPolicy& batching, const AdmissionPolicy& admission,
                bool trace, QuboSnapshot* snapshot) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (running_ || closed_ || horizon_ >= 0) throw std::logic_error("finite run unavailable");
        boundary_ = 0;
        clock_ = std::make_unique<VirtualClock>();
        running_ = true;
    }
    try {
        auto result = execute(batching, admission, trace, snapshot);
        std::lock_guard<std::mutex> lock(mutex_);
        running_ = false;
        return result;
    } catch (...) {
        std::lock_guard<std::mutex> lock(mutex_);
        running_ = false;
        throw;
    }
}

void Engine::start(Policy policy, ClockMode clock, Listener listener, bool trace, std::size_t capacity) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (running_ || closed_) throw std::logic_error("engine busy or closed");
    if (clock == ClockMode::wall && (!listener || !capacity || trace || !pending_.empty() || horizon_ >= 0))
        throw std::invalid_argument("wall service requires a listener, capacity, no trace and an empty inbox");
    if (policy != Policy::fcfs) {
        const bool oracle = scheduling_.kv == KvPolicy::oracle && !scheduling_.model_stop;
        if ((scheduling_.admission == Admission::short_first && !oracle) ||
            (scheduling_.admission == Admission::predicted_short && oracle))
            throw std::invalid_argument("short needs oracle KV, predicted-short needs non-oracle KV");
    }
    batching_for(policy);
    if (clock == ClockMode::wall) clock_ = std::make_unique<WallClock>();
    else clock_ = std::make_unique<VirtualClock>();
    mode_ = clock;
    listener_ = std::move(listener);
    capacity_ = capacity;
    boundary_ = 0;
    persistent_ = running_ = true;
    try {
        worker_ = std::thread([this, policy, trace] {
            try {
                const auto selector = make_admission(scheduling_.admission);
                report_ = execute(batching_for(policy), *selector, trace, nullptr);
            } catch (...) {
                std::lock_guard<std::mutex> guard(mutex_);
                failure_ = std::current_exception();
                closed_ = true;
            }
        });
    } catch (...) {
        persistent_ = running_ = false;
        mode_ = ClockMode::virtual_time;
        listener_ = {};
        throw;
    }
}

void Engine::advance_to(Time exclusive_us) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (failure_) std::rethrow_exception(failure_);
    if (closed_ || mode_ == ClockMode::wall || (running_ && horizon_ < 0))
        throw std::logic_error("manual virtual clock unavailable");
    if (exclusive_us < 0 || exclusive_us < horizon_)
        throw std::invalid_argument("virtual time cannot move backwards");
    horizon_ = exclusive_us;
    lock.unlock();
    ready_.notify_one();
}

void Engine::close() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        closed_ = true;
    }
    ready_.notify_one();
}

Run Engine::join() {
    if (!worker_.joinable()) throw std::logic_error("no engine worker to join");
    close();
    worker_.join();
    if (failure_) std::rethrow_exception(failure_);
    return std::move(report_);
}

}  // namespace llm_sim
