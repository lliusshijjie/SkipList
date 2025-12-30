# 性能调优要点

- 内存池：16 字节阶梯尺寸到 4KB，块 64B 对齐；空闲链路使用无锁 Treiber 栈，减少 malloc/free；`allocated_bytes/active_bytes` 便于观测碎片率。
- 节点布局：`alignas(64)`，指针紧凑数组，跳表头部单例；随机层概率 0.25，最大 32 层，forward 指针连续存放提升空间局部性。
- 并发回收：轻量 Epoch GC，批量 64 触发 epoch bump，`EpochManager` 计算最小活跃 epoch 后释放节点，避免 ABA 与过早释放。
- 伪共享规避：节点 64B 对齐；全局状态极少写入；迭代器持有 epoch guard 保证安全遍历。
- 编译：`-O3 -march=native -DNDEBUG -pthread`；可按需加入 `-flto`；生产建议使用 `perf stat -e cycles,instructions,cache-references,cache-misses` 观测缓存命中率。
- 压测：`--threads`、`--ops` 或 `--duration`、`--read_pct`、`--del_pct`、`--key_space`、`--prefill`、`--zipf`；输出 QPS、p50/p99/p999、内存占用；多线程场景下关注可扩展性与尾延迟。
- 进一步优化思路：预取下一跳指针（`__builtin_prefetch`）、批量生成随机层、分桶内存池（每线程 Arena）以降低跨核争用、利用 hugepage 或 NUMA 亲和性。

