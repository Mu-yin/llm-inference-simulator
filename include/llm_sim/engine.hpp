#pragma once

#include <cstddef>
#include <cstdint>
#include <condition_variable>
#include <memory>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace llm_sim {

using Time = std::int64_t;  // Microseconds on the simulation clock.
using TokenCount = std::int64_t;

enum class Policy { fcfs, static_batch, continuous };
enum class KvPolicy { oracle, maximum, dynamic, predicted };
enum class Admission { fifo, backfill, short_first, predicted_short, greedy, qubo };

struct Scheduling {
    KvPolicy kv = KvPolicy::oracle;
    Admission admission = Admission::fifo;
    bool adaptive_prefill = false;
    bool adaptive_batch = false;
    bool charge_planning = false;
    Time target_gap_us = 2000;
    bool model_stop = false;
};

struct Request {
    Time arrival_us;
    TokenCount input_tokens;
    TokenCount output_tokens;
    TokenCount max_output_tokens = 0;
};

struct Limits {
    TokenCount kv_tokens = 8192;
    int batch_size = 12;
    TokenCount step_tokens = 1536;
    TokenCount prefill_chunk_tokens = 0;  // Zero runs whole prompts.
};

struct WorkItem {
    std::size_t request_id;
    TokenCount context_tokens;
    TokenCount input_tokens;
    bool emits_token = false;
};

struct Batch {
    std::vector<WorkItem> decode;
    std::vector<WorkItem> prefill;
};

struct StepTiming {
    Time decode_us = 0;
    Time prefill_us = 0;
};

class ExecutionBackend {
public:
    virtual ~ExecutionBackend() = default;

    // Decode runs first. A prefill item may be a partial prompt.
    virtual StepTiming execute(const Batch& batch) = 0;
    virtual void reset() {}
    virtual bool stopped(std::size_t) const { return false; }
    virtual void release(std::size_t) {}
};

class SimulatedBackend final : public ExecutionBackend {
public:
    StepTiming execute(const Batch& batch) override;
};

struct RequestResult {
    Time admitted_us = 0;
    Time first_token_us = 0;
    Time finished_us = 0;
    Time prefill_service_us = 0;
    Time prefill_between_tokens_us = 0;
    Time replay_us = 0;
    Time own_decode_us = 0;
    Time other_decode_us = 0;
    Time planning_between_tokens_us = 0;
    TokenCount output_tokens = 0;
    TokenCount predicted_output = 0;
};

struct Event {
    Time time_us;
    std::size_t request_id;
    const char* type;
    TokenCount tokens;
    TokenCount used;
    TokenCount reserved;
};

struct Step {
    Time start_us;
    Time end_us;
    std::vector<std::size_t> decode;
    std::vector<std::size_t> prefill;
    std::vector<std::size_t> finished;
    TokenCount kv_peak_tokens;
    TokenCount kv_reserved_tokens;
    Time decode_us;
    Time prefill_us;
    TokenCount prefill_tokens;
    std::size_t waiting_before_admission;
    std::size_t live_limit;
    TokenCount prefill_budget;
    TokenCount chunk_limit;
    const char* blocked_by;
};

struct Metrics {
    Time makespan_us = 0;
    TokenCount generated_tokens = 0;
    double throughput = 0;
    double mean_ttft_ms = 0;
    double mean_tpot_ms = 0;
    std::size_t tpot_samples = 0;
    double mean_latency_ms = 0;
    TokenCount peak_kv_tokens = 0;
    TokenCount peak_reserved_tokens = 0;
    double p95_ttft_ms = 0;
    double p99_latency_ms = 0;
    double mean_queue_ms = 0;
    double mean_prefill_service_ms = 0;
    double mean_prefill_per_output_gap_ms = 0;
    Time max_inter_token_gap_us = 0;
    double p99_gap_ms = 0;
    double mean_idle_reservation = 0;
    double mean_waiting = 0;
    std::size_t pauses = 0;
    TokenCount recomputed_tokens = 0;
    std::size_t planning_calls = 0;
    std::size_t planning_fallbacks = 0;
    Time planning_us = 0;
    std::size_t kv_blocked_rounds = 0;
    std::size_t budget_blocked_rounds = 0;
    std::size_t batch_blocked_rounds = 0;
    std::size_t rounds = 0;
    std::size_t reduced_limit_rounds = 0;
};

struct Run {
    Metrics metrics;
    std::vector<RequestResult> requests;  // Same order as submitted.
    std::vector<Step> steps;              // Populated only when tracing is enabled.
    std::vector<Event> events;
};

struct QuboSnapshot;
class BatchingPolicy;
class AdmissionPolicy;
class EngineClock;
class RequestPool;
enum class ClockMode { virtual_time, wall };

struct OnlineEvent {
    enum class Kind { admitted, first_token, finished };
    Kind kind;
    std::uint64_t id;  // External IDs start at 1. Run stores ID n at index n-1.
    std::size_t slot;
    Time arrival_us;
    Time time_us;
    TokenCount generated;
};

class Engine {
public:
    using Listener = std::function<void(const OnlineEvent&)>;
    using Prepare = std::function<void(std::size_t)>;
    Engine(Limits limits, ExecutionBackend& backend, Scheduling scheduling = {});
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // Thread-safe. Virtual time preserves arrival_us, wall time stamps it here.
    std::uint64_t submit(Request request, Prepare prepare = {});
    // Run a finite virtual experiment to idle. Repeat to replay its input.
    Run run(Policy policy, bool trace = false, QuboSnapshot* snapshot = nullptr);
    Run run(const BatchingPolicy& batching, const AdmissionPolicy& admission,
            bool trace = false, QuboSnapshot* snapshot = nullptr);

    // Stay ready for more work even when idle. Only the worker uses the backend.
    void start(Policy policy, ClockMode clock, Listener listener = {},
               bool trace = false, std::size_t capacity = 256);
    // Call advance_to(0) before start to control when virtual rounds may begin.
    void advance_to(Time exclusive_us);
    void close();
    Run join();  // Drain. Virtual experiments return full reports, wall services stream events.

private:
    struct Pending {
        std::uint64_t id;
        Request request;
        Prepare prepare;
    };
    struct RunState;
    bool poll(RunState& run);
    void recover(RunState& run, Time now);
    void completePhase(RunState& run, const std::vector<WorkItem>& items,
                       bool prefill, Time done, Step& step);
    void emit(RunState& run, Time time, std::size_t slot, const char* type, TokenCount tokens);
    Run execute(const BatchingPolicy& batching, const AdmissionPolicy& admission,
                bool trace, QuboSnapshot* snapshot);
    Request validated(Request request) const;
    Limits limits_;
    ExecutionBackend& backend_;
    Scheduling scheduling_;
    std::mutex mutex_;
    std::condition_variable ready_;
    std::vector<Pending> pending_;
    std::uint64_t next_id_ = 1;
    Time boundary_ = 0;
    Time horizon_ = -1;  // Unrestricted until the caller opts into manual advancement.
    bool running_ = false;
    bool persistent_ = false;
    bool closed_ = false;
    ClockMode mode_ = ClockMode::virtual_time;
    std::unique_ptr<EngineClock> clock_;
    Listener listener_;
    std::size_t capacity_ = 0;
    std::size_t outstanding_ = 0;
    std::thread worker_;
    Run report_;
    std::exception_ptr failure_;
};

}  // namespace llm_sim
