#include "llm_sim/engine.hpp"
#include "llm_sim/clock.hpp"
#include "llm_sim/metrics.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace llm_sim {
namespace {
constexpr TokenCount max_request_tokens = 1'000'000;
constexpr Time max_arrival_us = 1'000'000'000'000;

Time add_time(Time now, Time duration) {
    if (duration < 0 || duration > std::numeric_limits<Time>::max() - now)
        throw std::overflow_error("simulation clock overflow");
    return now + duration;
}
}  // namespace

StepTiming SimulatedBackend::execute(const Batch& batch) {
    StepTiming timing;
    if (!batch.decode.empty()) {
        timing.decode_us = 750;
        for (const auto& item : batch.decode)
            timing.decode_us += 90 + item.context_tokens / 32;
    }
    if (!batch.prefill.empty()) {
        timing.prefill_us = 250;
        for (const auto& item : batch.prefill)
            timing.prefill_us += 4 * item.input_tokens;
    }
    return timing;
}

Engine::Engine(Limits limits, ExecutionBackend& backend, Scheduling scheduling)
    : limits_(limits), backend_(backend), scheduling_(scheduling) {
    if (limits_.kv_tokens <= 0 || limits_.batch_size <= 0 || limits_.step_tokens <= 0)
        throw std::invalid_argument("KV capacity, batch size and step token budget must be positive");
    if (limits_.prefill_chunk_tokens < 0)
        throw std::invalid_argument("prefill chunk size must be non-negative");
    if (scheduling_.target_gap_us <= 0 || scheduling_.target_gap_us > max_arrival_us)
        throw std::invalid_argument("target gap must be in [1, 10^12] microseconds");
}

Request Engine::validated(Request request) const {
    if (request.arrival_us < 0 || request.arrival_us > max_arrival_us ||
        request.input_tokens <= 0 || request.input_tokens > max_request_tokens ||
        request.output_tokens <= 0 || request.output_tokens > max_request_tokens)
        throw std::invalid_argument("arrival_us must be in [0, 10^12] and token counts in [1, 10^6]");
    if (!request.max_output_tokens) request.max_output_tokens = request.output_tokens;
    if (request.max_output_tokens < request.output_tokens || request.max_output_tokens > max_request_tokens)
        throw std::invalid_argument("maximum output must cover the requested output and be at most 10^6");
    const bool oracle = scheduling_.kv == KvPolicy::oracle && !scheduling_.model_stop;
    const auto output = oracle ? request.output_tokens : request.max_output_tokens;
    if (request.input_tokens + output - 1 > limits_.kv_tokens)
        throw std::invalid_argument("request requires more KV tokens than the engine capacity");
    if (!limits_.prefill_chunk_tokens && !scheduling_.adaptive_prefill && request.input_tokens > limits_.step_tokens)
        throw std::invalid_argument("request prompt exceeds the step token budget");
    return request;
}

// Each execution owns its queues, KV ledger, prediction history and measurements.
struct Engine::RunState {
    RequestPool pool;
    KVCacheManager kv;
    BatchBuilder builder;
    MetricsCollector metrics;
    bool trace;
    StepTiming previous{};

    RunState(const Engine& engine, const BatchingPolicy& batching,
             const AdmissionPolicy& admission, bool tracing)
        : kv(engine.limits_.kv_tokens, 0),
          builder(engine.limits_, engine.scheduling_, batching, admission),
          metrics(tracing, engine.mode_ == ClockMode::virtual_time), trace(tracing) {}
};

Run Engine::execute(const BatchingPolicy& batching, const AdmissionPolicy& admission,
                    bool trace, QuboSnapshot* snapshot) {
    backend_.reset();
    if (snapshot) *snapshot = {};
    RunState run(*this, batching, admission, trace);
    auto& pool = run.pool;
    auto& kv = run.kv;
    auto& metrics = run.metrics;
    while (poll(run)) {
        const auto now = clock_->now();
        recover(run, now);
        auto plan = run.builder.build(pool, kv, now, run.previous, snapshot);
        auto& step = plan.step;
        step.start_us = add_time(now, plan.planning_us);
        metrics.beginRound(plan, now);
        metrics.accountIdle(kv, plan.planning_us);
        for (const auto& job : plan.admissions) {
            const bool resume = pool.state(job.id).paused();
            kv.reserve(job.id, job.reservation);
            const auto paused = pool.admit(job.id, step.start_us);
            metrics.onAdmit(job, step.start_us, resume, paused);
            emit(run, step.start_us, job.id, resume ? "resume" : "admit", job.reservation);
        }

        const auto& batch = plan.batch;
        const auto timing = backend_.execute(batch);
        if ((batch.decode.empty() ? timing.decode_us != 0 : timing.decode_us <= 0) ||
            (batch.prefill.empty() ? timing.prefill_us != 0 : timing.prefill_us <= 0))
            throw std::logic_error("backend returned invalid phase durations");
        const auto decode_end = add_time(step.start_us, timing.decode_us);
        step.end_us = add_time(decode_end, timing.prefill_us);
        clock_->advanceTo(step.end_us);
        step.decode_us = timing.decode_us;
        step.prefill_us = timing.prefill_us;
        step.kv_peak_tokens = kv.used();
        step.kv_reserved_tokens = kv.reserved();
        completePhase(run, batch.decode, false, decode_end, step);
        metrics.addPrefill(timing.prefill_us);
        completePhase(run, batch.prefill, true, step.end_us, step);
        metrics.onStep(std::move(step));
        run.previous = timing;
    }
    if (kv.reserved() || kv.used()) throw std::logic_error("unreleased KV");
    return metrics.finalize(pool.requests(), clock_->now());
}

bool Engine::poll(RunState& run) {
    auto& pool = run.pool;
    std::unique_lock<std::mutex> lock(mutex_);
    const bool idle = pool.idle();
    if (idle && persistent_) boundary_ = clock_->now();
    if (persistent_) ready_.wait(lock, [&] {
        if (closed_) return true;
        if (idle && !pool.hasFuture() && pending_.empty()) return false;
        if (horizon_ < 0) return true;
        if (clock_->now() >= horizon_) return false;
        if (!idle || (pool.hasFuture() && pool.nextArrival() < horizon_)) return true;
        return std::any_of(pending_.begin(), pending_.end(), [&](const Pending& job) {
            return job.request.arrival_us < horizon_;
        });
    });
    // Finite runs retain their input for repeated policy comparisons.
    const auto cursor = persistent_ ? 0 : pool.requests().size();
    for (auto i = cursor; i < pending_.size(); ++i) {
        auto& job = pending_[i];
        const auto count = pool.requests().size();
        const auto slot = pool.insert(job.id, job.request, persistent_ ? std::move(job.prepare) : job.prepare);
        if (slot == count) run.kv.add_request();
        run.metrics.registerSlot(slot);
    }
    if (persistent_) pending_.clear();
    if (idle && !pool.hasFuture()) return false;
    if (idle) clock_->advanceTo(pool.nextArrival());
    boundary_ = clock_->now();
    lock.unlock();
    pool.releaseDue(boundary_);
    return true;
}

void Engine::recover(RunState& run, Time now) {
    if (scheduling_.kv != KvPolicy::dynamic && scheduling_.kv != KvPolicy::predicted) return;
    auto& pool = run.pool;
    const auto& active = pool.active();
    const auto needs_growth = [&](std::size_t id) {
        return pool.state(id).ready() && run.kv.full(id);
    };
    if (std::count_if(active.begin(), active.end(), needs_growth) > run.kv.available()) {
        while (active.size() > 1) {
            const auto id = active.back();
            run.kv.release(id);
            emit(run, now, id, "pause", pool.state(id).cached());
            backend_.release(id);
            run.metrics.onPause();
            pool.pauseNewest(now);
        }
    }
    for (auto id : active) if (needs_growth(id)) run.kv.reserve(id, 1);
}

void Engine::completePhase(RunState& run, const std::vector<WorkItem>& items,
                           bool prefill, Time done, Step& step) {
    auto& pool = run.pool;
    auto& metrics = run.metrics;
    const auto duration = prefill ? step.prefill_us : step.decode_us;
    metrics.accountIdle(run.kv, duration);
    std::vector<std::size_t> finished;
    for (const auto& item : items) {
        const auto id = item.request_id;
        const auto& current = pool.state(id);
        run.kv.append(id, item.input_tokens);
        if (prefill) {
            const bool replay = current.generated() > 0;
            const auto replayed = pool.prefill(id, item.input_tokens, done,
                                               metrics.prefillTime(), metrics.planningTime());
            metrics.onPrefill(id, done, duration, replayed, item.emits_token, replay);
        } else {
            const auto gap = pool.decode(id, done);
            metrics.onDecode(id, duration, gap);
        }
        emit(run, done, id, prefill ? "prefill" : "decode", item.input_tokens);
        if (item.emits_token) {
            emit(run, done, id, "token", current.generated());
            const auto& request = pool.requests()[id];
            const bool stop = scheduling_.model_stop
                ? (current.generated() >= request.max_output_tokens || backend_.stopped(id))
                : current.generated() == request.output_tokens;
            if (stop) finished.push_back(id);
        }
        if (run.trace) (prefill ? step.prefill : step.decode).push_back(id);
    }
    // Record the phase peak before releasing any of its completed sequences.
    step.kv_peak_tokens = std::max(step.kv_peak_tokens, run.kv.used());
    for (auto id : finished) {
        const auto& current = pool.state(id);
        metrics.onFinish(id, current, done);
        run.builder.observe(pool.requests()[id], current.generated());
        run.kv.release(id);
        backend_.release(id);
        pool.finish(id, mode_ == ClockMode::wall);
        emit(run, done, id, "finish", current.generated());
        if (run.trace) step.finished.push_back(id);
    }
}

void Engine::emit(RunState& run, Time time, std::size_t slot, const char* type, TokenCount tokens) {
    run.metrics.onEvent(time, slot, type, tokens, run.kv);
    if (!listener_) return;
    using Kind = OnlineEvent::Kind;
    const std::string_view name(type);
    Kind kind;
    if (name == "admit") kind = Kind::admitted;
    else if (name == "token" && tokens == 1) kind = Kind::first_token;
    else if (name == "finish") kind = Kind::finished;
    else return;
    if (mode_ == ClockMode::wall) {
        time = clock_->now();
        if (kind == Kind::finished) {
            std::lock_guard<std::mutex> lock(mutex_);
            --outstanding_;
        }
    }
    listener_({kind, run.pool.externalId(slot), slot, run.pool.requests()[slot].arrival_us,
               time, kind == Kind::admitted ? 0 : tokens});
}

}  // namespace llm_sim
