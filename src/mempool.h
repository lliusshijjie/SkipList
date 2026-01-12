#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

namespace sl {

class ThreadArena {
public:
    explicit ThreadArena(std::size_t arena_bytes = 1 << 20);
    ~ThreadArena();

    void* Alloc(std::size_t bytes);
    void Reset();

    std::size_t used_bytes() const { return used_bytes_; }

private:
    struct Block {
        uint8_t* data;
        std::size_t size;
        std::size_t used;
    };

    static constexpr std::size_t kAlign = 64;

    const std::size_t arena_bytes_;
    std::vector<Block> blocks_;
    std::size_t used_bytes_{0};
};

// Memory pool: hierarchical free list + block allocation, 64-byte alignment
class MemoryPool {
public:
    explicit MemoryPool(std::size_t page_bytes = 1 << 20);
    ~MemoryPool();

    void *Alloc(std::size_t bytes);
    void Free(void* p, std::size_t bytes);

    std::size_t allocated_bytes() const { return allocated_bytes_; }
    std::size_t active_bytes() const { return active_bytes_; }

private:
    struct FreeNode {
        FreeNode* next; 
    };

    struct Block {
        uint8_t* data;
        std::size_t size;
        std::size_t used;
    };

    struct SizeClass {
        std::atomic<FreeNode*> free_list{nullptr};
        std::atomic<std::size_t> free_count{0};
        std::vector<Block> blocks;
        std::mutex block_mu;
    };

    static constexpr std::size_t kAlign = 64;
    static constexpr std::size_t kMaxClass = 1 << 12;
    static constexpr std::size_t kClassStep = 16;
    static constexpr std::size_t kClasses = (kMaxClass + kClassStep - 1) / kClassStep;

    SizeClass* Class(std::size_t bytes);
    std::size_t ClassIndex(std::size_t bytes) const;
    std::size_t ClassSize(std::size_t idx) const;
    void * AllocFromBlock(SizeClass& sc, std::size_t need);

    const std::size_t page_bytes_;
    SizeClass classes_[kClasses];
    std::atomic<std::size_t> allocated_bytes_{0};
    std::atomic<std::size_t> active_bytes_{0};

};

} // namespace sl