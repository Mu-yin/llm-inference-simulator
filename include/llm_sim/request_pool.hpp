#pragma once

#include "llm_sim/request.hpp"
#include <deque>
#include <queue>
#include <tuple>
#include <utility>

namespace llm_sim {

// Only the worker changes membership. A slot identifies one request for its
// entire lifetime. External IDs break ties even when wall-clock slots are reused.
class RequestPool {
    using Arrival = std::tuple<Time, std::uint64_t, std::size_t>;
    std::priority_queue<Arrival, std::vector<Arrival>, std::greater<Arrival>> future_;
    std::deque<std::size_t> waiting_;
    std::vector<std::size_t> active_, available_;
    std::vector<Request> requests_;
    std::vector<RequestState> states_;
    std::vector<std::uint64_t> ids_;
    std::vector<Engine::Prepare> prepare_;
    bool recovering_ = false;

public:
    const auto& active() const { return active_; }
    const auto& waiting() const { return waiting_; }
    const auto& requests() const { return requests_; }
    const RequestState& state(std::size_t id) const { return states_.at(id); }
    std::uint64_t externalId(std::size_t slot) const { return ids_.at(slot); }
    bool idle() const { return active_.empty() && waiting_.empty(); }
    bool hasFuture() const { return !future_.empty(); }
    Time nextArrival() const { return std::get<0>(future_.top()); }
    bool recovering() const { return recovering_; }

    std::size_t insert(std::uint64_t id, Request request, Engine::Prepare prepare = {}) {
        auto slot = requests_.size();
        if (available_.empty()) {
            requests_.push_back(request);
            states_.emplace_back(request);
            ids_.push_back(id);
            prepare_.push_back(std::move(prepare));
        } else {
            slot = available_.back();
            available_.pop_back();
            requests_[slot] = request;
            states_[slot] = RequestState(request);
            ids_[slot] = id;
            prepare_[slot] = std::move(prepare);
        }
        future_.emplace(request.arrival_us, id, slot);
        return slot;
    }

    void releaseDue(Time now) {
        while (hasFuture() && nextArrival() <= now) {
            const auto slot = std::get<2>(future_.top());
            future_.pop();
            auto bind = std::move(prepare_[slot]);
            if (bind) bind(slot);
            waiting_.push_back(slot);
        }
    }

    Time admit(std::size_t id, Time now) {
        const auto it = std::find(waiting_.begin(), waiting_.end(), id);
        if (it == waiting_.end()) throw std::logic_error("request is not waiting");
        auto& current = states_[id];
        Time paused = 0;
        if (current.paused()) paused = current.resume(now);
        else current.admit(now);
        waiting_.erase(it);
        active_.push_back(id);
        return paused;
    }

    void pauseNewest(Time now) {
        if (active_.size() < 2) throw std::logic_error("must retain the oldest request");
        const auto id = active_.back();
        states_[id].pause(now);
        active_.pop_back();
        waiting_.push_front(id);
        recovering_ = true;
    }

    TokenCount prefill(std::size_t id, TokenCount count, Time done, Time prefill, Time planning) {
        return states_.at(id).prefill(count, done, prefill, planning);
    }

    Time decode(std::size_t id, Time done) { return states_.at(id).decode(done); }

    void finish(std::size_t id, bool recycle) {
        auto it = std::find(active_.begin(), active_.end(), id);
        if (it == active_.end()) throw std::logic_error("request is not active");
        states_[id].finish();
        active_.erase(it);
        if (recycle) available_.push_back(id);
        if (active_.empty()) recovering_ = false;
    }
};

}  // namespace llm_sim
