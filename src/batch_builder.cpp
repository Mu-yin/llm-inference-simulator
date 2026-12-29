#include "llm_sim/batch_builder.hpp"

#include <algorithm>
#include <chrono>
#include <stdexcept>

namespace llm_sim {
namespace {

std::size_t group(TokenCount input) {
    if (input <= 64) return 0;
    if (input <= 256) return 1;
    if (input <= 512) return 2;
    return 3;
}

void remember(std::deque<TokenCount>& history, TokenCount length) {
    if (history.size() == 128) history.pop_front();
    history.push_back(length);
}

TokenCount ranked(const std::deque<TokenCount>& history, std::size_t index) {
    std::vector<TokenCount> values(history.begin(), history.end());
    auto position = values.begin() + static_cast<std::ptrdiff_t>(index);
    std::nth_element(values.begin(), position, values.end());
    return *position;
}

}  // namespace

BatchBuilder::BatchBuilder(Limits limits, Scheduling scheduling, const BatchingPolicy& batching,
                           const AdmissionPolicy& selector)
    : limits_(limits), scheduling_(scheduling), batching_(batching), selector_(selector) {
    const int slots = batching.slots(limits.batch_size);
    if (slots < 1 || slots > limits.batch_size) throw std::logic_error("invalid batch capacity");
    batch_limit_ = static_cast<std::size_t>(slots);
}

void BatchBuilder::observe(const Request& request, TokenCount generated) {
    auto& bucket = buckets_[group(request.input_tokens)];
    remember(bucket.samples, generated);
    bucket.median = ranked(bucket.samples, (bucket.samples.size() - 1) / 2);
    if (scheduling_.kv == KvPolicy::predicted) remember(lengths_, generated);
}

TokenCount BatchBuilder::predict(const Request& request) const {
    if (scheduling_.kv == KvPolicy::oracle && !scheduling_.model_stop) return request.output_tokens;
    if (scheduling_.kv == KvPolicy::dynamic) return 1;
    if (scheduling_.kv != KvPolicy::predicted) return request.max_output_tokens;
    if (lengths_.empty()) return std::min<TokenCount>(32, request.max_output_tokens);
    return std::min(request.max_output_tokens, ranked(lengths_, (lengths_.size() * 9 + 9) / 10 - 1));
}

BatchPlan BatchBuilder::build(const RequestPool& pool, const KVCacheManager& kv, Time now,
                              StepTiming previous, QuboSnapshot* snapshot) const {
    BatchPlan plan;
    auto& batch = plan.batch;
    auto& step = plan.step;
    const auto& active = pool.active();
    const auto& waiting = pool.waiting();
    for (auto id : active) {
        const auto& current = pool.state(id);
        if (current.ready()) batch.decode.push_back({id, current.cached(), 1, true});
    }

    auto limit = batch_limit_;
    auto budget = limits_.step_tokens - static_cast<TokenCount>(batch.decode.size());
    auto chunk = limits_.prefill_chunk_tokens;
    const auto target = scheduling_.target_gap_us;
    if (scheduling_.adaptive_batch && previous.decode_us > target * 3 / 4)
        limit = std::max<std::size_t>(1, batch_limit_ * 2 / 3);
    if (scheduling_.adaptive_prefill && !batch.decode.empty()) {
        const auto headroom = target - std::min(target, previous.decode_us);
        const TokenCount allowance = previous.prefill_us > headroom ? 64 : (waiting.size() > 4 ? 256 : 128);
        budget = std::min(budget, allowance);
        chunk = chunk == 0 ? allowance : std::min(chunk, allowance);
    } else if (scheduling_.adaptive_prefill && chunk == 0) {
        chunk = limits_.step_tokens;
    }
    step.waiting_before_admission = waiting.size();
    step.live_limit = limit;
    step.prefill_budget = budget;
    step.chunk_limit = chunk;
    step.blocked_by = "none";
    plan.reduced = limit < batch_limit_;

    const auto prefill = [&](std::size_t id) {
        const auto& current = pool.state(id);
        auto count = std::min(current.remaining(), budget);
        if (chunk > 0) count = std::min(count, chunk);
        batch.prefill.push_back({id, current.cached(), count,
                                 current.generated() == 0 && count == current.remaining()});
        budget -= count;
        step.prefill_tokens += count;
    };
    for (auto id : active)
        if (budget > 0 && pool.state(id).remaining() > 0) prefill(id);

    const auto decision = [&](std::size_t id) {
        const auto& request = pool.requests().at(id);
        const auto& current = pool.state(id);
        const auto prediction = predict(request);
        auto required = request.input_tokens + prediction - 1;
        if (current.paused()) required = std::max(required, request.input_tokens + current.generated());
        return AdmissionDecision{id, required, prediction};
    };
    const bool admit = !pool.recovering() && (batching_.allowRefill() || active.empty());
    if (!waiting.empty() && !admit) step.blocked_by = pool.recovering() ? "recovery" : "batch_drain";

    auto free_kv = kv.available();
    const auto selected = [&](std::size_t id) {
        return std::any_of(plan.admissions.begin(), plan.admissions.end(),
                           [id](const auto& job) { return job.id == id; });
    };
    if (admit && active.size() < limit && !waiting.empty() && budget > 0) {
        using Clock = std::chrono::steady_clock;
        const auto start = scheduling_.charge_planning ? Clock::now() : Clock::time_point{};
        const auto slots = limit - active.size();
        const bool oracle = scheduling_.kv == KvPolicy::oracle && !scheduling_.model_stop;
        SchedulingContext context{{}, {static_cast<TokenCount>(slots), budget, free_kv},
                                  {static_cast<TokenCount>(batch_limit_), limits_.step_tokens, limits_.kv_tokens},
                                  oracle};
        const AdmissionPolicy& selector = batching_.strictOrder() ?
            static_cast<const AdmissionPolicy&>(fifo_) : selector_;
        const auto count = std::min(waiting.size(), selector.window(waiting.size(), slots));
        context.candidates.reserve(count);
        for (std::size_t j = 0; j < count; ++j) {
            const auto id = waiting[j];
            const auto& request = pool.requests()[id];
            const auto& current = pool.state(id);
            auto tokens = current.remaining();
            if (chunk > 0 || current.paused()) tokens = std::min(tokens, chunk > 0 ? chunk : budget);
            const auto job = decision(id);
            const auto rank = oracle ? job.prediction :
                std::min(request.max_output_tokens, buckets_[group(request.input_tokens)].median);
            context.candidates.push_back({id, tokens, job.reservation, job.prediction,
                                          now - request.arrival_us, chunk > 0 || current.paused(),
                                          current.paused(), rank});
        }
        auto choice = selector.plan(context);
        if (choice.planned) {
            plan.planned = true;
            plan.fallback = choice.fallback;
            if (scheduling_.charge_planning)
                plan.planning_us = std::chrono::ceil<std::chrono::microseconds>(Clock::now() - start).count();
            auto& sample = choice.snapshot;
            if (snapshot && sample.candidates.size() > snapshot->candidates.size() &&
                std::find(sample.assignment.begin(), sample.assignment.end(), 0) != sample.assignment.end()) {
                sample.time_us = now;
                *snapshot = std::move(sample);
            }
        }
        for (auto id : choice.selected_ids) {
            if (selected(id) || plan.admissions.size() >= slots || budget <= 0 ||
                std::find(waiting.begin(), waiting.begin() + static_cast<std::ptrdiff_t>(count), id)
                    == waiting.begin() + static_cast<std::ptrdiff_t>(count))
                throw std::logic_error("invalid selection or batch limit exceeded");
            const auto& current = pool.state(id);
            if (chunk == 0 && !current.paused() && current.remaining() > budget)
                throw std::logic_error("admission exceeds token budget");
            const auto job = decision(id);
            if (job.reservation > free_kv) throw std::logic_error("admission exceeds KV capacity");
            free_kv -= job.reservation;
            plan.admissions.push_back(job);
            prefill(id);
        }
    }
    const auto next = std::find_if_not(waiting.begin(), waiting.end(), selected);
    if (next != waiting.end()) {
        plan.full = active.size() + plan.admissions.size() >= limit;
        if (admit && plan.full) step.blocked_by = "batch_limit";
        else if (admit) {
            const auto& current = pool.state(*next);
            if (budget == 0 || (chunk == 0 && !current.paused() && current.remaining() > budget))
                step.blocked_by = "token_budget";
            else if (decision(*next).reservation > free_kv) step.blocked_by = "kv_capacity";
        }
    }
    if (batch.decode.empty() && batch.prefill.empty())
        throw std::logic_error("scheduler could not admit an individually feasible request");
    return plan;
}

}  // namespace llm_sim
