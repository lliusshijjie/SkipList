# SkipLists - 高性能无锁跳表

基于 C++17 实现的高性能、无锁并发跳表，对标 Redis/LevelDB 核心数据结构。

## 核心特性
- **无锁并发**：基于 CAS 与 Epoch-based GC 实现高性能并发读写。
- **内存池管理**：分层 Slab 内存池，64B 对齐，减少碎片与系统调用；支持 Hugepage 大页内存分配。
- **缓存优化**：紧凑型节点布局（64B 对齐），指针预取优化，批量随机层数生成，最大化 L1/L2 命中率。
- **高性能回收**：轻量级 Epoch 回收机制，支持海量数据动态增删。
- **可扩展性**：无锁栈优化，Per-thread Arena 架构，减少跨核争用。

## 性能表现 (WSL2/Ubuntu 20.04)
```text
./benchmark --threads 4 --ops 100000
skiplist ops=100000 time=0.009 s qps=10775641 p50=0.22 us p99=1.07 us p999=2.94 us mem=8.25 MB
pool_allocated=10.00 MB pool_active=8.25 MB

./benchmark --threads 5 --ops 2000000
skiplist ops=2000000 time=0.230 s qps=8692477 p50=0.40 us p99=1.31 us p999=4.26 us mem=17.69 MB
pool_allocated=20.00 MB pool_active=17.69 MB

./benchmark --threads 4 --ops 2000000 --read_pct 80 --del_pct 10 --key_space 2000000 --prefill 500000 --zipf
skiplist ops=2000000 time=0.354 s qps=5654228 p50=0.53 us p99=1.61 us p999=5.88 us mem=44.22 MB
pool_allocated=47.00 MB pool_active=44.22 MB
```

### 性能优化提升
- 预取优化：FindPosition 添加指针预取，提升缓存命中率
- 批量随机层数：缓存256个随机数，减少生成器调用开销
- 无锁栈优化：空闲链表长度阈值限制，防止单线程垄断
- Hugepage 支持：大页内存分配，减少TLB miss
- Per-thread Arena：线程本地内存池架构，降低跨核争用

## 构建与运行
### WSL / Linux
```bash
mkdir build && cd build
cmake .. && make -j$(nproc)
./benchmark --threads 4 --ops 2000000 --read_pct 80 --del_pct 10 --key_space 2000000 --prefill 500000 --zipf
```

## 调优指引
详见 `docs/perf_tuning.md`。

