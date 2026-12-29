#include "llm_sim/metrics.hpp"
#include <algorithm>
#include <string_view>
#include <utility>

namespace llm_sim {
namespace {
double nearest_rank_ms(std::vector<Time>& samples, std::size_t percentile) {
    std::sort(samples.begin(), samples.end());
    const auto rank = (samples.size() / 100) * percentile
        + ((samples.size() % 100) * percentile + 99) / 100;
    return static_cast<double>(samples[rank - 1]) / 1000.0;
}
}  // namespace

void MetricsCollector::registerSlot(std::size_t slot) {
    if (slot == run_.requests.size()) run_.requests.emplace_back();
    else run_.requests.at(slot) = {};
}

void MetricsCollector::beginRound(const BatchPlan& plan, Time now) {
    auto& m = run_.metrics;
    if (m.rounds == 0) first_arrival_ = now;
    ++m.rounds;
    if (plan.reduced) ++m.reduced_limit_rounds;
    if (plan.planned) ++m.planning_calls;
    if (plan.fallback) ++m.planning_fallbacks;
    m.planning_us += plan.planning_us;
    if (plan.full) ++m.batch_blocked_rounds;
    const std::string_view reason(plan.step.blocked_by);
    if (reason == "token_budget") ++m.budget_blocked_rounds;
    if (reason == "kv_capacity") ++m.kv_blocked_rounds;
}

void MetricsCollector::onAdmit(const AdmissionDecision& job, Time now, bool resume, Time paused) {
    if (resume) {
        paused_area_ += static_cast<double>(paused);
    } else {
        auto& sample = run_.requests.at(job.id);
        sample.admitted_us = now;
        sample.predicted_output = job.prediction;
    }
}

void MetricsCollector::accountIdle(const KVCacheManager& kv, Time duration) {
    idle_area_ += static_cast<double>(kv.reserved() - kv.used()) * static_cast<double>(duration);
}

void MetricsCollector::onPrefill(std::size_t id, Time done, Time duration, TokenCount replayed,
                                 bool emits, bool replay) {
    auto& sample = run_.requests.at(id);
    sample.prefill_service_us += duration;
    if (replay) sample.replay_us += duration;
    if (emits) sample.first_token_us = done;
    run_.metrics.recomputed_tokens += replayed;
}

void MetricsCollector::onDecode(std::size_t id, Time duration, Time gap) {
    run_.requests.at(id).own_decode_us += duration;
    if (keep_history_) gaps_.push_back(gap);
    auto& peak = run_.metrics.max_inter_token_gap_us;
    peak = std::max(peak, gap);
}

void MetricsCollector::onFinish(std::size_t id, const RequestState& current, Time done) {
    auto& sample = run_.requests.at(id);
    sample.finished_us = done;
    sample.output_tokens = current.generated();
    const Time all_prefill = prefill_ - current.firstPrefill();
    sample.prefill_between_tokens_us = all_prefill - sample.replay_us;
    sample.planning_between_tokens_us = planningTime() - current.firstPlanning();
    sample.other_decode_us = done - sample.first_token_us - all_prefill
        - sample.own_decode_us - sample.planning_between_tokens_us;
}

void MetricsCollector::onEvent(Time time, std::size_t id, const char* type, TokenCount tokens,
                               const KVCacheManager& kv) {
    if (trace_) run_.events.push_back({time, id, type, tokens, kv.used(), kv.reserved()});
}

void MetricsCollector::onStep(Step step) {
    auto& m = run_.metrics;
    m.peak_kv_tokens = std::max(m.peak_kv_tokens, step.kv_peak_tokens);
    m.peak_reserved_tokens = std::max(m.peak_reserved_tokens, step.kv_reserved_tokens);
    if (trace_) run_.steps.push_back(std::move(step));
}

Run MetricsCollector::finalize(const std::vector<Request>& requests, Time end) {
    if (!keep_history_ || requests.empty()) return {};
    auto& metrics = run_.metrics;
    metrics.makespan_us = end - first_arrival_;
    std::vector<Time> ttft_samples, latency_samples;
    ttft_samples.reserve(requests.size());
    latency_samples.reserve(requests.size());
    for (std::size_t id = 0; id < requests.size(); ++id) {
        const auto& request = requests[id];
        const auto& sample = run_.requests.at(id);
        const auto ttft = sample.first_token_us - request.arrival_us;
        const auto latency = sample.finished_us - request.arrival_us;
        metrics.generated_tokens += sample.output_tokens;
        metrics.mean_ttft_ms += static_cast<double>(ttft);
        metrics.mean_latency_ms += static_cast<double>(latency);
        ttft_samples.push_back(ttft);
        latency_samples.push_back(latency);
        metrics.mean_queue_ms += static_cast<double>(sample.admitted_us - request.arrival_us);
        metrics.mean_prefill_service_ms += static_cast<double>(sample.prefill_service_us);
        if (sample.output_tokens > 1) {
            const auto intervals = static_cast<double>(sample.output_tokens - 1);
            metrics.mean_prefill_per_output_gap_ms += static_cast<double>(sample.prefill_between_tokens_us) / intervals;
            metrics.mean_tpot_ms += static_cast<double>(sample.finished_us - sample.first_token_us) / intervals;
            ++metrics.tpot_samples;
        }
    }
    const double span = static_cast<double>(metrics.makespan_us);
    metrics.throughput = 1e6 * static_cast<double>(metrics.generated_tokens) / span;
    const double scale = 1000.0 * static_cast<double>(requests.size());
    metrics.mean_ttft_ms /= scale;
    metrics.mean_latency_ms /= scale;
    metrics.mean_waiting = (paused_area_ + metrics.mean_queue_ms) / span;
    metrics.mean_queue_ms /= scale;
    metrics.mean_prefill_service_ms /= scale;
    metrics.p95_ttft_ms = nearest_rank_ms(ttft_samples, 95);
    metrics.p99_latency_ms = nearest_rank_ms(latency_samples, 99);
    if (!gaps_.empty()) metrics.p99_gap_ms = nearest_rank_ms(gaps_, 99);
    metrics.mean_idle_reservation = idle_area_ / span;
    if (metrics.tpot_samples > 0) {
        metrics.mean_tpot_ms /= 1000.0 * static_cast<double>(metrics.tpot_samples);
        metrics.mean_prefill_per_output_gap_ms /= 1000.0 * static_cast<double>(metrics.tpot_samples);
    }
    return std::move(run_);
}

}  // namespace llm_sim
