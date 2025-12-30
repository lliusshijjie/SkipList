# SkipLists - 高性能无锁跳表

基于 C++17 实现的高性能、无锁并发跳表，对标 Redis/LevelDB 核心数据结构。

## 核心特性
- **无锁并发**：基于 CAS 与 Epoch-based GC 实现高性能并发读写。
- **内存池管理**：分层 Slab 内存池，Cacheline 对齐，减少碎片与系统调用。
- **缓存优化**：紧凑型节点布局（64B 对齐），最大化 L1/L2 命中率。
- **高性能回收**：轻量级 Epoch 回收机制，支持海量数据动态增删。

## 性能表现 (WSL2/Ubuntu 20.04)
```text
./benchmark --threads 4 --ops 100000
skiplist ops=100000 time=0.010 s qps=9929310 p50=0.20 us p99=1.71 us p999=4.49 us mem=8.24 MB
pool_allocated=9.31 MB pool_active=8.24 MB

./benchmark --threads 5 --ops 2000000
skiplist ops=2000000 time=0.239 s qps=8354844 p50=0.44 us p99=1.37 us p999=7.90 us mem=17.73 MB
pool_allocated=21.31 MB pool_active=17.73 MB

./benchmark --threads 4 --ops 2000000 --read_pct 80 --del_pct 10 --key_space 2000000 --prefill 500000 --zipf
skiplist ops=2000000 time=0.457 s qps=4378753 p50=0.60 us p99=2.21 us p999=10.44 us mem=44.22 MB
pool_allocated=49.82 MB pool_active=44.22 MB
```

## 构建与运行
### WSL / Linux
```bash
mkdir build && cd build
cmake .. && make -j$(nproc)
./benchmark --threads 4 --ops 2000000 --read_pct 80 --del_pct 10 --key_space 2000000 --prefill 500000 --zipf
```

## 调优指引
详见 `docs/perf_tuning.md`。

