// 编译 g++ -std=c++11 -O2 -Wall -Wextra -pedantic -static -s sim.cpp -o sim.exe
// 入口见 main，在线调度见 Engine::run，离线优化见 solveQubo。
// C++11. All times are simulated milliseconds. KV is counted in token slots.
#include <algorithm>
#include <cmath>
#include <deque>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
using namespace std;

// Job 保留原始输入。每次实验独立构造 Request，不能复用已完成的状态。
struct Job {
    int arrival, input, output;
};
class Request {
    Job job;
    int generated, processed = 0;
    double start, first, finish;

public:
    explicit Request(Job j) : job(j), generated(0), start(-1), first(-1), finish(-1) {}
    int limit() const { return job.input + job.output; }
    int kv() const { return processed + generated; }
    bool ready() const { return processed == job.input; }
    int prefill(int budget) {
        int consumed = min(budget, job.input - processed);
        processed += consumed;
        return consumed; }
    bool done() const { return generated == job.output; }
    void admit(double t) {
        if (start >= 0 || t < job.arrival)
            throw logic_error("invalid admission");
        start = t;
    }
    void decode(double t) {
        if (start < 0 || !ready() || done())
            throw logic_error("invalid decode");
        if (++generated == 1)
            first = t;
        if (done())
            finish = t;
    }
    double ttft() const { return first - job.arrival; }
    double latency() const { return finish - job.arrival; }
    double tpot() const { return generated > 1 ? (finish - first) / (generated - 1) : 0; }
    void write(ostream &o) const {
        o << job.arrival << ',' << job.input << ',' << job.output << ',' << start << ',' << first
          << ',' << finish << ',' << ttft() << ',';
        if (generated > 1)
            o << tpot();
        o << ',' << latency() << '\n';
    }
};
// 入批时按输入和目标输出预留，实际占用只计已写入的 token。
struct Batch {
    vector<int> ids;
    int reserved = 0;
    void add(int id, const Request &r) {
        ids.push_back(id);
        reserved += r.limit();
    }
};
// 返回等待队列中的下标。-1 表示这一轮不再接纳请求。
struct Policy {
    virtual bool allowRefill() const { return true; }
    virtual ~Policy() = default;
    virtual const char *name() const = 0;
    virtual int slots(int capacity) const { return capacity; }
    virtual int choose(const deque<int> &, const vector<Job> &, int, double) const = 0;
};
struct Continuous : Policy {
    const char *name() const override { return "FIFO"; }
    int choose(const deque<int> &q, const vector<Job> &jobs, int free, double) const override {
        const Job &j = jobs[q.front()];
        return j.input + j.output <= free ? 0 : -1;
    }
};
struct FCFS : Continuous {
    const char *name() const override { return "FCFS"; }
    int slots(int) const override { return 1; }
};
// 固定批只在空批开始时接纳。首轮可同时接纳多条，此后必须等整批完成。
struct FixedBatch : Continuous {
    bool allowRefill() const override { return false; }
    const char *name() const override { return "FIXED"; }
};
struct ShortFirst : Continuous {
    const char *name() const override { return "SHORT"; }
    int choose(const deque<int> &q, const vector<Job> &jobs, int free, double now) const override {
        // 等待超过阈值后，给最老的请求保留下一个机会。
        if (now - jobs[q.front()].arrival >= 80)
            return Continuous::choose(q, jobs, free, now);
        int best = -1;
        for (int k = 0; k < int(q.size()); ++k) {
            const Job &j = jobs[q[k]];
            if (j.input + j.output <= free && (best < 0 || j.output < jobs[q[best]].output))
                best = k;
        }
        return best;
    }
};
// 队首暂时放不下时，允许后面的首个可行请求补位。
// 最老请求已等 80 ms 后停止绕行，不假设能在 80 ms 内完成。
struct Backfill : Continuous {
    const char *name() const override { return "FILL"; }
    int choose(const deque<int> &q, const vector<Job> &jobs, int free, double now) const override {
        for (int i = 0; i < int(q.size()); ++i) {
            const Job &j = jobs[q[i]];
            if (j.input + j.output <= free)
                return i;
            if (i == 0 && now - j.arrival >= 80)
                break;
        }
        return -1;
    }
};
struct Result {
    long long tokens = 0, rounds = 0;
    int peak = 0, count = 0;
    double duration = 0, ttft = 0, tpot = 0, latency = 0, p95 = 0;
    double rate() const { return tokens * 1000.0 / duration; }
};
ostream &operator<<(ostream &o, const Result &s) {
    o << s.tokens << ',' << s.rounds << ',' << s.duration << ',' << s.rate() << ',' << s.ttft
      << ',';
    if (s.count)
        o << s.tpot;
    else
        o << "NA";
    return o << ',' << s.latency << ',' << s.p95 << ',' << s.peak;
}
class Engine {
    int slots, capacity, chunk;

public:
    Engine(int b, int c, int budget = 10000000) : slots(b), capacity(c), chunk(budget) {
        if (chunk < 1 || b < 1 || b > 1024 || c < 1 || c > 10000000)
            throw invalid_argument("invalid limits");
    }
    Result run(const vector<Job> &jobs, const Policy &policy, ostream *detail = nullptr,
               ostream *trace = nullptr, const string &prefix = "",
               vector<double> *completion = nullptr) const {
        if (jobs.empty())
            throw invalid_argument("empty input");
        vector<Request> r;
        int last = 0;
        for (auto j : jobs) {
            if (j.arrival < last || j.input < 1 || j.output < 1 || j.input > capacity ||
                j.output > capacity - j.input)
                throw invalid_argument("check arrival order, lengths or KV capacity");
            r.emplace_back(j);
            last = j.arrival;
        }
        Batch batch;
        deque<int> waiting;
        int next = 0, n = int(r.size()), completed = 0;
        // 以 0.0005 ms 为整数时间单位，避免小数累加使边界到达推迟一轮。
        const long long scale = 2000;
        long long ticks = jobs[0].arrival * scale;
        Result s;
        if (completion)
            completion->clear();
        while (completed < n) {
            // 空闲时直接跳到下次到达。轮内到达的请求下一轮才有资格入批。
            if (batch.ids.empty() && waiting.empty())
                ticks = max(ticks, scale * jobs[next].arrival);
            double now = double(ticks) / scale;
            while (next < n && jobs[next].arrival <= now)
                waiting.push_back(next++);
            int input = 0;
            const bool admitNow = batch.ids.empty() || policy.allowRefill();
            while (admitNow && !waiting.empty() && int(batch.ids.size()) < policy.slots(slots)) {
                int k = policy.choose(waiting, jobs, capacity - batch.reserved, now);
                if (k < 0)
                    break;
                int id = waiting[k];
                waiting.erase(waiting.begin() + k);
                r[id].admit(now);
                batch.add(id, r[id]);

            }
            if (batch.ids.empty())
                throw logic_error("stalled");
            // Share a prefill budget in admission order. Only ready requests decode.
            for (int id : batch.ids)
                input += r[id].prefill(chunk - input);
            long long pre = input ? 600 + 50LL * input : 0;
            int context = 0, decoding = 0;
            for (int id : batch.ids)
                if (r[id].ready()) {
                    context += r[id].kv();
                    ++decoding;
                }
            long long step = decoding ? 2000 + 240LL * decoding + context : 0;
            ticks += pre + step;
            now = double(ticks) / scale;
            ++s.rounds;
            if (trace)
                *trace << prefix << policy.name() << ',' << s.rounds << ',' << now << ','
                       << double(pre) / scale << ',' << double(step) / scale << ',';
            // 先统计释放前的峰值，再把未完成者保留到下一轮。
            Batch remaining;
            int used = 0;
            for (int id : batch.ids) {
                if (trace)
                    *trace << id << ' ';
                if (r[id].ready()) {
                    r[id].decode(now);
                    ++s.tokens;
                }
                used += r[id].kv();
                if (r[id].done())
                    ++completed;
                else
                    remaining.add(id, r[id]);
            }
            if (used > batch.reserved || batch.reserved > capacity)
                throw logic_error("KV overflow");
            s.peak = max(s.peak, used);
            if (trace)
                *trace << ',' << used << ',' << batch.reserved << ',' << remaining.reserved << '\n';
            batch = remaining;
        }
        s.duration = double(ticks - scale * jobs[0].arrival) / scale;
        vector<double> times;
        for (int i = 0; i < n; ++i) {
            if (detail) {
                *detail << prefix << policy.name() << ',' << i << ',';
                r[i].write(*detail);
            }
            if (completion)
                completion->push_back(r[i].latency() + jobs[i].arrival);
            s.ttft += r[i].ttft();
            s.latency += r[i].latency();
            times.push_back(r[i].latency());
            if (jobs[i].output > 1) {
                s.tpot += r[i].tpot();
                ++s.count;
            }
        }
        sort(times.begin(), times.end());
        s.p95 = times[int(ceil(n * 0.95)) - 1];
        s.ttft /= n;
        s.latency /= n;
        if (s.count)
            s.tpot /= s.count;
        if (batch.reserved != 0 || !waiting.empty())
            throw logic_error("unfinished work");
        return s;
    }
};
// 不同策略共用同一条到达流，种子只由场景和组号确定。
vector<Job> generate(int mode, int repeat = 0) {
    mt19937 rng(20261215 + mode + 3 * repeat);
    vector<Job> a;
    int t = 0;
    for (int i = 0; i < 120; ++i) {
        if (i)
            t += rng() % (mode == 0 ? 121 : mode == 1 ? 4 : 11);
        int x = 16 + rng() % 49, y = 8 + rng() % 25;
        if (mode == 2 && rng() % 4 == 0) {
            x += 128;
            y += 96;
        }
        a.push_back({t, x, y});
    }
    return a;
}
void check(bool ok) {
    if (!ok)
        throw logic_error("test failed");
}
void test() {
    FCFS f;
    Continuous c;
    ShortFirst h;
    Engine e(2, 32);
    vector<Job> a = {{0, 2, 4}, {0, 2, 1}, {0, 2, 2}};
    Result x = e.run(a, c);
    check(x.rounds == 4 && x.tokens == 7 && x.peak == 9 && x.count == 2);
    check(e.run(a, f).rounds == 7);
    FixedBatch fixedBatch;
    check(e.run(a, fixedBatch).rounds == 6);
    check(Engine(1, 32).run(a, fixedBatch).duration == e.run(a, f).duration);
    check(Engine(1, 32).run(a, c).duration == e.run(a, f).duration);
    check(Engine(2, 6).run(a, c).rounds == 7);
    Result one = e.run({{8, 2, 1}}, c);
    check(one.count == 0 && abs(one.ttft - 1.471) < 1e-8);
    check(abs(e.run({{0, 2, 1}, {100, 2, 1}}, c).duration - 101.471) < 1e-8);
    for (auto bad : vector<vector<Job>>{{}, {{0, 32, 1}}, {{0, 1, 0}}, {{3, 1, 1}, {1, 2, 2}}}) {
        try {
            e.run(bad, c);
            check(false);
        } catch (const invalid_argument &) {
        }
    }
    check(h.choose({0, 1}, a, 32, 0) == 1 && h.choose({0, 1}, a, 32, 81) == 0);
    Backfill fill;
    check(fill.choose({0, 1}, a, 3, 0) == 1 && fill.choose({0, 1}, a, 3, 80) == -1);
    // 单 token 请求结束后，空闲时钟跳到第 2 ms。
    check(abs(Engine(1, 32).run({{0, 2, 1}, {2, 2, 1}}, f).duration - 3.471) < 1e-8);
    cout << "Self-tests passed\n";
}

// 小规模离线实验：一位变量表示某个可行请求集合是否被选为第一批或第二批。
// 两个批次不重叠。每批内按真实的仿真规则逐轮解码，完成者立即退出。
struct Option {
    int mask, size, work, reserve;
    double span, sum;
};
struct Qubo {
    vector<vector<double>> q; // 上三角矩阵，非对角项只计一次
    double offset = 0;
    explicit Qubo(int n) : q(n, vector<double>(n)) {}
    // 将 penalty*(sum(x_i)-1)^2 展开，利用 x_i^2=x_i。
    void exactlyOne(const vector<int> &group, double penalty) {
        offset += penalty;
        for (int i : group) {
            q[i][i] -= penalty;
            for (int j : group)
                if (i < j)
                    q[i][j] += 2 * penalty;
        }
    }
    // 深度优先枚举所有比特串。加入一个 1 时只增加新涉及的项。
    void search(int i, unsigned bits, double cost, double &best, unsigned &solution) const {
        if (i == int(q.size())) {
            if (cost < best) {
                best = cost;
                solution = bits;
            }
            return;
        }
        search(i + 1, bits, cost, best, solution);
        cost += q[i][i];
        for (int j = 0; j < i; ++j)
            if (bits & (1u << j))
                cost += q[j][i];
        search(i + 1, bits | (1u << i), cost, best, solution);
    }
};
void ensureOutput(ofstream &file) {
    file.close();
    if (!file)
        throw runtime_error("cannot save report; close open spreadsheets and retry");
}
void solveQubo() {
    const vector<Job> jobs = {{0, 24, 28}, {0, 32, 6}, {0, 8, 16}, {0, 12, 4}};
    const int maxWork = 55, maxKV = 90;
    vector<Option> options;
    Continuous fifo;
    // 首轮预填充和解码合计处理 sum(input+1) 个 token，之后只有解码。
    for (int mask = 1; mask < 15; ++mask) {
        vector<Job> subset;
        int work = 0, kv = 0;
        for (int i = 0; i < 4; ++i)
            if (mask & (1 << i)) {
                subset.push_back(jobs[i]);
                work += jobs[i].input + 1;
                kv += jobs[i].input + jobs[i].output;
            }
        if (work > maxWork || kv > maxKV)
            continue;
        Result r = Engine(3, maxKV).run(subset, fifo);
        options.push_back(
            {mask, int(subset.size()), work, kv, r.duration, r.latency * subset.size()});
    }
    int m = int(options.size());
    Qubo model(2 * m);
    const double penalty = 1000;
    ofstream vars("variables.csv"), matrix("Q.csv"), plans("plans.csv"), sol("solution.txt");
    vars << "index,wave,mask,work,KV,span,sum_ms\n" << fixed << setprecision(4);
    for (int wave = 0; wave < 2; ++wave) {
        vector<int> group;
        for (int i = 0; i < m; ++i) {
            int k = wave * m + i;
            const Option &a = options[i];
            group.push_back(k);
            vars << k << ',' << wave + 1 << ',' << a.mask << ',' << a.work << ',' << a.reserve
                 << ',' << a.span << ',' << a.sum << '\n';
            model.q[k][k] += a.sum;
        }
        model.exactlyOne(group, penalty);
    }
    for (int bit = 0; bit < 4; ++bit) {
        vector<int> group;
        for (int i = 0; i < 2 * m; ++i)
            if (options[i % m].mask & (1 << bit))
                group.push_back(i);
        model.exactlyOne(group, penalty);
    }
    for (int i = 0; i < m; ++i)
        for (int j = 0; j < m; ++j)
            model.q[i][m + j] += options[i].span * options[j].size;
    matrix << fixed << setprecision(4);
    for (const auto &row : model.q) {
        for (int j = 0; j < 2 * m; ++j)
            matrix << (j ? "," : "") << row[j];
        matrix << '\n';
    }
    double best = 1e100, reference = 1e100;
    unsigned bits = 0;
    model.search(0, 0, model.offset, best, bits);
    plans << "first_mask,second_mask,mean_ms,selected\n" << fixed << setprecision(6);
    int chosen = 0;
    for (int i = 0; i < m; ++i)
        for (int j = 0; j < m; ++j) {
            const Option &a = options[i], &b = options[j];
            if ((a.mask ^ b.mask) != 15)
                continue;
            double cost = a.sum + b.sum + a.span * b.size;
            reference = min(reference, cost);
            bool hit = bits == ((1u << i) | (1u << (m + j)));
            if (hit) {
                ++chosen;
                check(abs(cost - best) < 1e-6);
            }
            plans << a.mask << ',' << b.mask << ',' << cost / 4 << ',' << hit << '\n';
        }
    check(chosen == 1 && reference < penalty && abs(best - reference) < 1e-6);
    sol << fixed << setprecision(6) << "offset " << model.offset << "\nbits (index 0 first) ";
    for (int i = 0; i < 2 * m; ++i)
        sol << ((bits >> i) & 1);
    sol << "\nminimum total ms " << best << "\nmean ms " << best / 4 << "\n";
    cout << fixed << setprecision(6) << "QUBO: " << 2 * m << " bits, " << (1u << (2 * m))
         << " states, optimal mean " << best / 4 << " ms\n";
    ensureOutput(vars);
    ensureOutput(matrix);
    ensureOutput(plans);
    ensureOutput(sol);
}
int parameter(const string &s) {
    if (s.empty() || s.find_first_not_of("0123456789") != string::npos)
        throw invalid_argument("expected a positive integer");
    return stoi(s);
}
vector<Job> readJobs(const string &path, int capacity) {
    ifstream in(path);
    if (!in)
        throw invalid_argument("cannot open input");
    vector<Job> jobs;
    string line;
    long long total = 0;
    int number = 0;
    while (getline(in, line)) {
        if (++number == 1 && line.compare(0, 3, "\xEF\xBB\xBF") == 0)
            line.erase(0, 3);
        if (line.find_first_not_of(" \r\t") == string::npos)
            continue;
        istringstream row(line);
        Job j;
        string extra;
        if (!(row >> j.arrival >> j.input >> j.output) || (row >> extra) || j.arrival < 0 ||
            (!jobs.empty() && j.arrival < jobs.back().arrival) || j.input < 1 || j.output < 1 ||
            j.input > capacity || j.output > capacity - j.input)
            throw invalid_argument("bad row or KV overflow at line " + to_string(number));
        total += j.output;
        if (total > 1000000 || jobs.size() >= 10000)
            throw invalid_argument("input too large");
        jobs.push_back(j);
    }
    if (in.bad() || jobs.empty())
        throw invalid_argument("unreadable or empty input");
    return jobs;
}
void printRow(const string &label, const Policy &p, const Result &r) {
    cout << left << setw(10) << label << setw(8) << p.name() << right << setw(10) << r.rate()
         << setw(10) << r.ttft;
    if (r.count)
        cout << setw(8) << r.tpot;
    else
        cout << setw(8) << "NA";
    cout << setw(10) << r.latency << setw(10) << r.p95 << setw(7) << r.peak << '\n';
}
// 每个负载独立汇总。P95 先在每组计算，再跨组平均。
struct Aggregate {
    double rate = 0, rateSquared = 0, first = 0, gap = 0, mean = 0, tail = 0, peak = 0;
    int n = 0, wins = 0;
    void add(const Result &r, double fifoMean) {
        ++n;
        rate += r.rate();
        rateSquared += r.rate() * r.rate();
        first += r.ttft;
        gap += r.tpot;
        mean += r.latency;
        tail += r.p95;
        peak += r.peak;
        if (r.latency + 1e-8 < fifoMean)
            ++wins;
    }
    void write(ostream &out) const {
        double sd = sqrt(max(0.0, (rateSquared - rate * rate / n) / (n - 1)));
        out << n << ',' << rate / n << ',' << sd << ',' << first / n << ',' << gap / n << ','
            << mean / n << ',' << tail / n << ',' << peak / n << ',' << wins << '\n';
    }
};

void experiments(const vector<const Policy *> &policies, const string &header) {
    ofstream trials("trials.csv"), stress("stress.csv"), averages("averages.csv"),
        sweep("sweep.csv");
    trials << "seed," << header << fixed << setprecision(6);
    stress << "seed," << header << fixed << setprecision(6);
    sweep << "batch,KV_limit," << header << fixed << setprecision(6);
    averages << "case,budget,policy,n,tok_s,sd_tok_s,TTFT,TPOT,mean_ms,P95_ms,KV_peak,mean_wins_vs_"
                "FIFO\n"
             << fixed << setprecision(6);
    const string names[] = {"sparse", "dense", "mixed"};
    Continuous fifo;
    cout << "\n30 runs per row (means in ms; rate in token/s)\n"
         << "Case        KV  Policy     tok/s      TTFT    TPOT      Mean       P95\n";
    for (int setting = 0; setting < 4; ++setting) {
        int mode = min(setting, 2), budget = setting == 3 ? 384 : 1024;
        Engine engine(8, budget);
        vector<Aggregate> totals(policies.size());
        ostream &stream = setting == 3 ? stress : trials;
        for (int t = 0; t < 30; ++t) {
            const vector<Job> jobs = generate(mode, t);
            vector<Result> results;
            double fifoMean = 0;
            for (auto p : policies) {
                results.push_back(engine.run(jobs, *p));
                if (string(p->name()) == "FIFO")
                    fifoMean = results.back().latency;
                stream << 20261215 + 3 * t + mode << ',' << names[mode] << ',' << p->name() << ','
                       << results.back() << '\n';
            }
            for (size_t i = 0; i < results.size(); ++i)
                totals[i].add(results[i], fifoMean);
            if (setting == 1 && t == 0) {
                for (int size : {1, 2, 4, 8, 16})
                    sweep << size << ",1024,dense,FIFO," << Engine(size, 1024).run(jobs, fifo)
                          << '\n';
                sweep << "8,256,dense,FIFO," << Engine(8, 256).run(jobs, fifo) << '\n';
            }
        }
        for (size_t i = 0; i < policies.size(); ++i) {
            const Aggregate &a = totals[i];
            averages << names[mode] << ',' << budget << ',' << policies[i]->name() << ',';
            a.write(averages);
            cout << left << setw(9) << names[mode] << right << setw(5) << budget << "  " << left
                 << setw(7) << policies[i]->name() << right << setw(9) << a.rate / a.n << setw(10)
                 << a.first / a.n << setw(8) << a.gap / a.n << setw(10) << a.mean / a.n << setw(10)
                 << a.tail / a.n << '\n';
        }
    }
    ensureOutput(averages);
    ensureOutput(trials);
    ensureOutput(sweep);
    ensureOutput(stress);
}

// 只改变 C 的输入长度。两种策略使用相同的两个位置和缓存预算。
// 输出每个请求的完成时刻，便于检查总耗时和平均时延是否同向变化。
void compareRefill() {
    Engine engine(2, 1024);
    FixedBatch fixed;
    Continuous fifo;
    ofstream out("crossover.csv");
    out << "input_C,fixed_A,fixed_B,fixed_C,fifo_A,fifo_B,fifo_C,fixed_end,fifo_end,"
           "fixed_mean,fifo_mean,delta_mean\n"
        << std::fixed << setprecision(6);
    int firstLoss = 0;
    for (int length = 1; length <= 512; ++length) {
        vector<Job> jobs = {{0, 2, 4}, {0, 2, 1}, {0, length, 2}};
        vector<double> a, b;
        Result x = engine.run(jobs, fixed, nullptr, nullptr, "", &a);
        Result y = engine.run(jobs, fifo, nullptr, nullptr, "", &b);
        double diff = y.latency - x.latency;
        out << length;
        for (double t : a)
            out << ',' << t;
        for (double t : b)
            out << ',' << t;
        out << ',' << x.duration << ',' << y.duration << ',' << x.latency << ',' << y.latency << ','
            << diff << '\n';
        if (!firstLoss && diff > 0)
            firstLoss = length;
    }
    ensureOutput(out);
    cout << "Three-request example: FIFO mean first exceeds FIXED at C input = " << firstLoss
         << " tokens\n";
}

int main(int argc, char **argv) {
    try {
        test();
        if (argc != 1 && argc != 2 && argc != 4 && argc != 5)
            throw invalid_argument("sim [input.txt [batch KV [prefill_budget]]]");
        if (argc == 2 && string(argv[1]) == "--qubo") {
            solveQubo();
            return 0;
        }
        int b = argc >= 4 ? parameter(argv[2]) : 8;
        int k = argc >= 4 ? parameter(argv[3]) : 1024;
        Engine engine(b, k, argc == 5 ? parameter(argv[4]) : 10000000);
        bool custom = argc > 1;
        vector<Job> input;
        if (custom)
            input = readJobs(argv[1], k);
        FCFS f;
        Continuous c;
        Backfill fill;
        ShortFirst h;
        FixedBatch fixedBatch;
        vector<const Policy *> policies = {&f, &fixedBatch, &c, &fill, &h};
        string file = argc == 5 ? "chunk_" : custom ? "custom_" : "";
        ofstream summary(file + "summary.csv"), details(file + "requests.csv"),
            trace(file + "trace.csv");
        if (!summary || !details || !trace)
            throw runtime_error("output unavailable");
        string header = "case,policy,tokens,rounds,ms,tok_s,TTFT,TPOT,mean_ms,P95_ms,KV_peak\n";
        summary << header << fixed << setprecision(6);
        details << "case,policy,id,arrival,input,output,start,first,finish,TTFT,TPOT,total\n"
                << fixed << setprecision(6);
        trace << "case,policy,round,end_ms,prefill_ms,decode_ms,ids,KV_used,reserved_before,"
                 "reserved_after\n"
              << fixed << setprecision(4);
        cout << fixed << setprecision(2)
             << (custom ? "Custom input. " : "First seed of each case. ") << "Batch " << b
             << "   KV " << k << "   Time unit: ms\n"
             << "Case      Policy       tok/s      TTFT    TPOT      Mean       P95     KV\n";
        string names[] = {"sparse", "dense", "mixed", "custom"};
        for (int m = custom ? 3 : 0; m < (custom ? 4 : 3); ++m) {
            vector<Job> jobs = custom ? input : generate(m);
            for (auto p : policies) {
                Result r = engine.run(jobs, *p, &details, &trace, names[m] + ",");
                summary << names[m] << ',' << p->name() << ',' << r << '\n';
                printRow(names[m], *p, r);
            }
        }
        ensureOutput(summary);
        ensureOutput(details);
        ensureOutput(trace);
        if (!custom) {
            experiments(policies, header);
            compareRefill();
            solveQubo();
        }
        cout << "Saved " << file << "summary.csv, " << file << "requests.csv, " << file
             << "trace.csv\n";
        return 0;
    } catch (const exception &e) {
        cerr << "Error: " << e.what() << '\n';
        return 1;
    }
}
