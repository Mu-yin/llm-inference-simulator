#pragma once

#include "llm_sim/batch_builder.hpp"

namespace llm_sim {

// One collector per run. A persistent wall-clock service never stores old gaps.
class MetricsCollector {
    Run run_;
    std::vector<Time> gaps_;
    Time first_arrival_ = 0, prefill_ = 0;
    double idle_area_ = 0, paused_area_ = 0;
    bool trace_, keep_history_;

public:
    MetricsCollector(bool trace, bool keep_history) : trace_(trace), keep_history_(keep_history) {}
    void registerSlot(std::size_t slot);
    void beginRound(const BatchPlan& plan, Time now);
    void onAdmit(const AdmissionDecision& job, Time now, bool resume, Time paused);
    void onPause() { ++run_.metrics.pauses; }
    void accountIdle(const KVCacheManager& kv, Time duration);
    void onPrefill(std::size_t id, Time done, Time duration, TokenCount replayed, bool emits, bool replay);
    void onDecode(std::size_t id, Time duration, Time gap);
    void onFinish(std::size_t id, const RequestState& current, Time done);
    void onEvent(Time time, std::size_t id, const char* type, TokenCount tokens, const KVCacheManager& kv);
    void onStep(Step step);
    Time planningTime() const { return run_.metrics.planning_us; }
    Time prefillTime() const { return prefill_; }
    void addPrefill(Time duration) { prefill_ += duration; }
    Run finalize(const std::vector<Request>& requests, Time end);
};

}  // namespace llm_sim
