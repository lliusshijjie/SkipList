#include <atomic>
#include <chrono>
#include <cstdint>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>
#include <random>

#include "../src/skiplist.h"
#include "report.h"

using namespace std::chrono;

struct Options {
    uint64_t prefill = 100000;
    uint64_t ops = 1000000;
    uint64_t key_space = 1000000;
    int threads = 1;
    int read_pct = 80;
    int del_pct = 10;
    int duration_sec = 0;
    bool zipf = false;
};

Options Parse(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto get = [&](int& idx) -> std::string { return (idx + 1 < argc) ? argv[++idx] : ""; };
        if (a == "--threads") o.threads = std::atoi(get(i).c_str());
        else if (a == "--ops") o.ops = std::strtoull(get(i).c_str(), nullptr, 10);
        else if (a == "--prefill") o.prefill = std::strtoull(get(i).c_str(), nullptr, 10);
        else if (a == "--key_space") o.key_space = std::strtoull(get(i).c_str(), nullptr, 10);
        else if (a == "--read_pct") o.read_pct = std::atoi(get(i).c_str());
        else if (a == "--del_pct") o.del_pct = std::atoi(get(i).c_str());
        else if (a == "--duration") o.duration_sec = std::atoi(get(i).c_str());
        else if (a == "--zipf") o.zipf = true;
    }
    if (o.read_pct + o.del_pct > 100) o.read_pct = 80, o.del_pct = 10;
    return o;
}

uint64_t SampleKey(std::mt19937& rng, const Options& opt) {
    std::uniform_real_distribution<double> uni(0.0, 1.0);
    double u = uni(rng);
    if (opt.zipf) {
        double skew = 1.1;
        double v = std::pow(u, skew);
        return static_cast<uint64_t>(v * opt.key_space);
    }
    std::uniform_int_distribution<uint64_t> dist(0, opt.key_space);
    return dist(rng);
}

int main(int argc, char** argv) {
    Options opt = Parse(argc, argv);
    sl::MemoryPool pool(1 << 20);
    sl::SkipList<uint64_t, uint64_t> list(32, 0.25, &pool);

    for (uint64_t i = 0; i < opt.prefill; ++i) {
        list.Insert(i, i);
    }

    std::atomic<uint64_t> counter{0};
    std::vector<std::thread> workers;
    std::vector<sl::Report> reports(opt.threads);
    auto start = steady_clock::now();
    auto end_time = opt.duration_sec > 0 ? start + seconds(opt.duration_sec) : steady_clock::time_point::max();

    auto worker = [&](int id) {
        std::mt19937 rng(std::random_device{}() + id);
        sl::Report rep;
        while (true) {
        uint64_t idx = counter.fetch_add(1, std::memory_order_relaxed);
        if (opt.duration_sec == 0 && idx >= opt.ops) break;
        if (opt.duration_sec > 0 && steady_clock::now() > end_time) break;
        uint64_t key = SampleKey(rng, opt);
        int dice = rng() % 100;
        auto t0 = steady_clock::now();
        if (dice < opt.read_pct) {
            uint64_t v;
            list.Find(key, &v);
        } else if (dice < opt.read_pct + opt.del_pct) {
            list.Erase(key);
        } else {
            list.Insert(key, key);
        }
        auto t1 = steady_clock::now();
        if ((idx & 15) == 0) {
            rep.AddLatency(duration<double, std::micro>(t1 - t0).count());
        }
        rep.ops++;
        }
        rep.seconds = duration<double>(steady_clock::now() - start).count();
        reports[id] = rep;
    };

    for (int i = 0; i < opt.threads; ++i) workers.emplace_back(worker, i);
    for (auto& t : workers) t.join();

    sl::Report total;
    for (auto& r : reports) total.Merge(r);
    total.seconds = duration<double>(steady_clock::now() - start).count();
    total.bytes = pool.active_bytes();
    total.Print("skiplist");

    std::printf("pool_allocated=%.2f MB pool_active=%.2f MB\n",
                pool.allocated_bytes() / 1048576.0,
                pool.active_bytes() / 1048576.0);
    return 0;
}

