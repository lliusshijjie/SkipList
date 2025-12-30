#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace sl {

struct Report {
    uint64_t ops = 0;
    double seconds = 0;
    uint64_t bytes = 0;
    std::vector<double> samples_us;

    void AddLatency(double us) { samples_us.push_back(us); }

    void Merge(const Report& o) {
        ops += o.ops;
        bytes += o.bytes;
        samples_us.insert(samples_us.end(), o.samples_us.begin(), o.samples_us.end());
    }

    double Percentile(double p) const {
        if (samples_us.empty()) return 0;
        std::vector<double> v = samples_us;
        std::sort(v.begin(), v.end());
        std::size_t idx = static_cast<std::size_t>(p * (v.size() - 1));
        return v[idx];
    }

    void Print(const std::string& label) const {
        double qps = ops / seconds;
        double avg = samples_us.empty() ? 0 : Percentile(0.5);
        double p99 = Percentile(0.99);
        double p999 = Percentile(0.999);
        std::printf("%s ops=%llu time=%.3f s qps=%.0f p50=%.2f us p99=%.2f us p999=%.2f us mem=%.2f MB\n",
                    label.c_str(),
                    static_cast<unsigned long long>(ops),
                    seconds,
                    qps,
                    avg,
                    p99,
                    p999,
                    bytes / 1048576.0);
    }
};

}  // namespace sl

