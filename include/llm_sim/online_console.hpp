#pragma once

#include "llm_sim/engine.hpp"

#include <iostream>
#include <sstream>
#include <string>

namespace llm_sim {

// Line protocol shared by the simulated and llama.cpp front ends.
template<class Submit, class Output>
Run online_console(ExecutionBackend& backend, Limits limits, Scheduling scheduling, Policy policy,
                   const char* format, Submit submit, Output output,
                   ClockMode clock = ClockMode::wall, bool trace = false) {
    using Kind = OnlineEvent::Kind;
    std::mutex console;
    auto listener = [&](const OnlineEvent& event) {
        std::ostringstream message;
        const auto label = event.kind == Kind::admitted ? "admit" :
                           event.kind == Kind::first_token ? "first" : "done";
        message << label << " id=" << event.id << " at_us=" << event.time_us
                << " elapsed_us=" << event.time_us - event.arrival_us;
        if (event.kind == Kind::finished) {
            message << " tokens=" << event.generated;
            const auto answer = output(event.slot);
            if (!answer.empty()) {
                std::string escaped;
                for (char c : answer) {
                    if (c == '\n') escaped += "\\n";
                    else if (c == '\r') escaped += "\\r";
                    else if (c == '\\' || c == '"') { escaped += '\\'; escaped += c; }
                    else escaped += c;
                }
                message << " text=\"" << escaped << '"';
            }
        }
        std::lock_guard<std::mutex> lock(console);
        std::cout << message.str() << std::endl;
    };
    Engine service(limits, backend, scheduling);
    if (clock == ClockMode::virtual_time) service.advance_to(0);
    service.start(policy, clock, listener, trace);
    std::cout << "ready " << format;
    if (clock == ClockMode::virtual_time) std::cout << " | advance exclusive_us";
    std::cout << " | quit" << std::endl;
    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line == "quit") break;
        if (line.empty()) continue;
        std::lock_guard<std::mutex> lock(console);
        try {
            std::istringstream input(line);
            if (clock == ClockMode::virtual_time && line.rfind("advance ", 0) == 0) {
                Time limit;
                std::string command;
                if (!(input >> command >> limit) || !(input >> std::ws).eof())
                    throw std::invalid_argument("expected advance exclusive_us");
                service.advance_to(limit);
                std::cout << "advance until_us=" << limit << std::endl;
                continue;
            }
            const auto id = submit(service, input);
            std::cout << "accepted id=" << id << std::endl;
        } catch (const std::exception& e) {
            std::cout << "rejected " << e.what() << std::endl;
        }
    }
    auto result = service.join();
    std::cout << "closed" << std::endl;
    return result;
}

}  // namespace llm_sim
