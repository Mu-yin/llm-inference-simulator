#pragma once

#include "llm_sim/kv_cache.hpp"
#include "llm_sim/request_pool.hpp"
#include "llm_sim/scheduler.hpp"
#include <array>

namespace llm_sim {

struct AdmissionDecision {
    std::size_t id;
    TokenCount reservation, prediction;
};

struct BatchPlan {
    Batch batch;
    std::vector<AdmissionDecision> admissions;
    Step step{};
    bool full = false;
    bool reduced = false;
    bool planned = false;
    bool fallback = false;
    Time planning_us = 0;
};

// Planning reads the pool and KV ledger. Only Engine may commit a plan.
class BatchBuilder {
    Limits limits_;
    Scheduling scheduling_;
    const BatchingPolicy& batching_;
    const AdmissionPolicy& selector_;
    const FifoPolicy fifo_;
    std::size_t batch_limit_;
    struct Bucket {
        std::deque<TokenCount> samples;
        TokenCount median = 32;
    };
    std::array<Bucket, 4> buckets_;
    std::deque<TokenCount> lengths_;
    TokenCount predict(const Request& request) const;
public:
    BatchBuilder(Limits limits, Scheduling scheduling, const BatchingPolicy& batching,
                 const AdmissionPolicy& selector);
    void observe(const Request& request, TokenCount generated);
    BatchPlan build(const RequestPool& pool, const KVCacheManager& kv, Time now,
                    StepTiming previous, QuboSnapshot* snapshot = nullptr) const;
};

}  // namespace llm_sim
