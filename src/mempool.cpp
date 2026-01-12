#include "mempool.h"

#include <new>
#include <algorithm>

#ifndef _WIN32
#include <sys/mman.h>
#endif

namespace sl {

namespace {
inline std::size_t AlignUp(std::size_t x, std::size_t a) {
    return (x + (a - 1)) & ~(a - 1);
}

void* AllocateHuge(std::size_t bytes) {
#ifndef _WIN32
    constexpr std::size_t kHugePageSize = 2 << 20;
    std::size_t aligned = AlignUp(bytes, kHugePageSize);
    void* ptr = mmap(nullptr, aligned, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_HUGETLB, -1, 0);
    if (ptr != MAP_FAILED) {
        return ptr;
    }
#endif
    return nullptr;
}

void FreeHuge(void* ptr, std::size_t bytes) {
#ifndef _WIN32
    constexpr std::size_t kHugePageSize = 2 << 20;
    std::size_t aligned = AlignUp(bytes, kHugePageSize);
    if (ptr) {
        munmap(ptr, aligned);
    }
#endif
}
} // namespace

ThreadArena::ThreadArena(std::size_t arena_bytes)
    : arena_bytes_(AlignUp(arena_bytes, kAlign)) {}

ThreadArena::~ThreadArena() {
    for (auto& b : blocks_) {
        ::operator delete[] (b.data, std::align_val_t(kAlign));
    }
}

void* ThreadArena::Alloc(std::size_t bytes) {
    std::size_t need = AlignUp(bytes, kAlign);
    if (!blocks_.empty()) {
        Block& b = blocks_.back();
        std::size_t off = AlignUp(b.used, kAlign);
        if (off + need <= b.size) {
            b.used = off + need;
            used_bytes_ += need;
            return b.data + off;
        }
    }

    uint8_t* buf = static_cast<uint8_t*>(::operator new[](arena_bytes_, std::align_val_t(kAlign)));
    blocks_.push_back({buf, arena_bytes_, need});
    used_bytes_ += need;
    return buf;
}

void ThreadArena::Reset() {
    for (auto& b : blocks_) {
        b.used = 0;
    }
    used_bytes_ = 0;
}

MemoryPool::MemoryPool(std::size_t page_bytes) : page_bytes_(AlignUp(page_bytes, kAlign)) {}

MemoryPool::~MemoryPool() {
    for (auto& sc : classes_) {
        for (auto &b : sc.blocks) {
            if (b.size >= (1 << 20)) {
                FreeHuge(b.data, b.size);
            } else {
                ::operator delete[] (b.data, std::align_val_t(kAlign));
            }
        }
    }
}

std::size_t MemoryPool::ClassIndex(std::size_t bytes) const {
    return bytes > kMaxClass ? kMaxClass : (AlignUp(bytes, kClassStep) / kClassStep) - 1;
}

std::size_t MemoryPool::ClassSize(std::size_t idx) const {
    return (idx + 1) * kClassStep;
}

MemoryPool::SizeClass* MemoryPool::Class(std::size_t bytes) {
    std::size_t idx = ClassIndex(bytes);
    return idx >= kClasses ? nullptr : &classes_[idx];
}

void* MemoryPool::AllocFromBlock(SizeClass& sc, std::size_t need) {
    std::lock_guard<std::mutex> g(sc.block_mu);
    if (!sc.blocks.empty()) {
        Block &b = sc.blocks.back();
        std::size_t off = AlignUp(b.used, kAlign);
        if (off + need <= b.size) {
            b.used = off + need;
            active_bytes_.fetch_add(need, std::memory_order_relaxed);
            return b.data + off;
        }
    } 

    const std::size_t block_bytes = std::max<std::size_t>(page_bytes_, AlignUp(need * 256, kAlign));
    uint8_t* buf = nullptr;
    
    if (block_bytes >= (1 << 20)) {
        buf = static_cast<uint8_t*>(AllocateHuge(block_bytes));
    }
    
    if (!buf) {
        buf = static_cast<uint8_t*>(::operator new[](block_bytes, std::align_val_t(kAlign)));
    }
    
    sc.blocks.push_back({buf, block_bytes, need});
    allocated_bytes_.fetch_add(block_bytes, std::memory_order_relaxed);
    active_bytes_.fetch_add(need, std::memory_order_relaxed);

    return buf;
}

void* MemoryPool::Alloc(std::size_t bytes) {
    std::size_t need = AlignUp(bytes, kAlign);
    SizeClass *sc = Class(need);
    if (!sc) {
        void *p = ::operator new[](need, std::align_val_t(kAlign));
        allocated_bytes_.fetch_add(need, std::memory_order_relaxed);
        active_bytes_.fetch_add(need, std::memory_order_relaxed);
        return p;
    }

    constexpr std::size_t kMaxFreeList = 256;
    FreeNode *head = sc->free_list.load(std::memory_order_relaxed);
    std::size_t count = 0;
    while (head && count < kMaxFreeList) {
        FreeNode *next = head->next;
        if (sc->free_list.compare_exchange_weak(head, next, std::memory_order_acq_rel)) {
            sc->free_count.fetch_sub(1, std::memory_order_relaxed);
            active_bytes_.fetch_add(need, std::memory_order_relaxed);
            return head;
        }
        count++;
    }

    return AllocFromBlock(*sc, need);
}

void MemoryPool::Free(void* p, std::size_t bytes) {
    if (!p) return;
    std::size_t need = AlignUp(bytes, kAlign);
    SizeClass* sc = Class(need);
    if (!sc) {
        ::operator delete[](p, std::align_val_t(kAlign));
        active_bytes_.fetch_sub(need, std::memory_order_relaxed);
        return;
    }

    auto* node = static_cast<FreeNode*>(p);
    FreeNode* head = sc->free_list.load(std::memory_order_acquire);
      
    do {
        node->next = head;
    } while (!sc->free_list.compare_exchange_weak(head, node, std::memory_order_acq_rel));
    sc->free_count.fetch_add(1, std::memory_order_relaxed);
    active_bytes_.fetch_sub(need, std::memory_order_relaxed);
}

} // namespace sl;

