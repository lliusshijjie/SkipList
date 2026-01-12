#pragma once
#include <atomic>
#include <cassert>
#include <cstdint>
#include <random>
#include <vector>
#include <mutex>
#include <array>

#include "mempool.h"

namespace sl {

class EpochManager {
    public:
    struct Guard {
        explicit Guard(EpochManager& m) : mgr(m) { mgr.Enter(); }
        ~Guard() { mgr.Exit(); }
        EpochManager& mgr;
    };

    EpochManager() = default;

    void Enter() {
        ThreadState* s = Local();
        s->active.store(true, std::memory_order_release);
        s->epoch.store(global_epoch_.load(std::memory_order_acquire), std::memory_order_relaxed);
    }
    void Exit() {
        ThreadState* s = local_state_;
        s->active.store(false, std::memory_order_release);
    }
    uint64_t GlobalEpoch() const { return global_epoch_.load(std::memory_order_relaxed); }
    uint64_t Bump() { return global_epoch_.fetch_add(1, std::memory_order_acq_rel) + 1; }
    uint64_t MinEpoch() {
        uint64_t min = global_epoch_.load(std::memory_order_acquire);
        ThreadState* p = head_.load(std::memory_order_acquire);
        while (p) {
        if (p->active.load(std::memory_order_acquire)) {
            uint64_t e = p->epoch.load(std::memory_order_relaxed);
            if (e < min) min = e;
        }
        p = p->next;
        }
        return min;
    }

    private:
    struct ThreadState {
        std::atomic<bool> active{false};
        std::atomic<uint64_t> epoch{0};
        ThreadState* next{nullptr};
    };

    ThreadState* Local() {
        if (!local_state_) {
        auto* s = new ThreadState();
        std::lock_guard<std::mutex> g(reg_mu_);
        s->next = head_.load(std::memory_order_relaxed);
        head_.store(s, std::memory_order_relaxed);
        local_state_ = s;
        }
        return local_state_;
    }

    static thread_local ThreadState* local_state_;
    std::atomic<ThreadState*> head_{nullptr};
    std::atomic<uint64_t> global_epoch_{1};
    std::mutex reg_mu_;
};

inline thread_local EpochManager::ThreadState* EpochManager::local_state_ = nullptr;

template <typename K, typename V, typename Compare = std::less<K>>
class SkipList {
    private:
    static constexpr int kMaxLevelStatic = 64;
    static constexpr std::size_t kRetireBatch = 64;

    struct alignas(64) Node {
        K key;
        V value;
        int top;
        std::atomic<Node*> next[1];
    };

    static Node* Mark(Node* p) {
        return reinterpret_cast<Node*>(reinterpret_cast<uintptr_t>(p) | 1ULL);
    }
    static Node* Ref(Node* p) {
        return reinterpret_cast<Node*>(reinterpret_cast<uintptr_t>(p) & ~1ULL);
    }
    static bool Marked(Node* p) { return (reinterpret_cast<uintptr_t>(p) & 1ULL) != 0; }

    Node* NewNode(const K& key, const V& value, int level) {
        assert(level >= 1 && level <= max_level_);
        std::size_t bytes = sizeof(Node) + sizeof(std::atomic<Node*>) * (level - 1);
        void* mem = pool_->Alloc(bytes);
        Node* n = new (mem) Node{key, value, level};
        for (int i = 0; i < level; ++i) n->next[i].store(nullptr, std::memory_order_relaxed);
        return n;
    }

    void DestroyNode(Node* n) {
        std::size_t bytes = sizeof(Node) + sizeof(std::atomic<Node*>) * (n->top - 1);
        n->~Node();
        pool_->Free(n, bytes);
    }

    int RandomLevel() {
        thread_local std::mt19937 rng(std::random_device{}());
        thread_local std::uniform_real_distribution<double> dist(0.0, 1.0);
        thread_local std::array<int, 256> cached_levels{};
        thread_local size_t cache_idx = 256;

        if (cache_idx >= 256) {
            for (size_t i = 0; i < 256; ++i) {
                int lvl = 1;
                while (lvl < max_level_ && dist(rng) < prob_) ++lvl;
                cached_levels[i] = lvl;
            }
            cache_idx = 0;
        }
        return cached_levels[cache_idx++];
    }

    bool FindPosition(const K& key, Node** preds, Node** succs) {
        bool found = false;
    retry:
        Node* pred = head_;
        for (int level = max_level_ - 1; level >= 0; --level) {
        Node* curr = Ref(pred->next[level].load(std::memory_order_acquire));
        while (true) {
            if (!curr) break;
            Node* succ = curr->next[level].load(std::memory_order_acquire);
            __builtin_prefetch(succ);
            if (Marked(succ)) {
            if (!pred->next[level].compare_exchange_strong(
                    curr, Ref(succ), std::memory_order_acq_rel)) {
                goto retry;
            }
            curr = Ref(pred->next[level].load(std::memory_order_acquire));
            continue;
            }
            if (cmp_(curr->key, key)) {
            pred = curr;
            curr = Ref(succ);
            } else {
            break;
            }
        }
        preds[level] = pred;
        succs[level] = curr;
        }
        if (succs[0] && !cmp_(key, succs[0]->key) && !cmp_(succs[0]->key, key)) found = true;
        return found;
    }

    bool Link(std::array<Node*, kMaxLevelStatic>& preds, std::array<Node*, kMaxLevelStatic>& succs, Node* node, int lvl) {
        for (int i = 0; i < lvl; ++i) {
        node->next[i].store(succs[i], std::memory_order_relaxed);
        }
        if (!preds[0]->next[0].compare_exchange_strong(succs[0], node, std::memory_order_acq_rel)) {
        return false;
        }
        for (int i = 1; i < lvl; ++i) {
        while (true) {
            if (preds[i]->next[i].compare_exchange_strong(succs[i], node, std::memory_order_acq_rel)) {
            break;
            }
            FindPosition(node->key, preds.data(), succs.data());
        }
        }
        return true;
    }

    void RetireNode(Node* n) {
        std::size_t bytes = sizeof(Node) + sizeof(std::atomic<Node*>) * (n->top - 1);
        auto epoch = epoch_.GlobalEpoch();
        retired_.push_back({n, bytes, epoch});
        if (retired_.size() >= kRetireBatch) epoch_.Bump();
        Collect();
    }

    void Collect() {
        uint64_t min_epoch = epoch_.MinEpoch();
        auto it = retired_.begin();
        while (it != retired_.end()) {
        if (it->epoch + 1 < min_epoch) {
            DestroyNode(static_cast<Node*>(it->ptr));
            it = retired_.erase(it);
        } else {
            ++it;
        }
        }
    }

    struct Retired {
        void* ptr;
        std::size_t bytes;
        uint64_t epoch;
    };

    static thread_local std::vector<Retired> retired_;

    int max_level_;
    double prob_;
    Compare cmp_;
    MemoryPool* pool_;
    bool owned_pool_;
    Node* head_;
    EpochManager epoch_;

    public:
    explicit SkipList(int max_level = 32, double p = 0.25, MemoryPool* pool = nullptr,
                        Compare cmp = Compare())
        : max_level_(max_level),
            prob_(p),
            cmp_(cmp),
            pool_(pool ? pool : new MemoryPool()),
            owned_pool_(pool == nullptr) {
        assert(max_level_ > 0 && max_level_ <= kMaxLevelStatic);
        head_ = NewNode(K{}, V{}, max_level_);
        for (int i = 0; i < max_level_; ++i) head_->next[i].store(nullptr, std::memory_order_relaxed);
    }

    ~SkipList() {
        Node* n = Ref(head_);
        while (n) {
        Node* nxt = Ref(n->next[0].load(std::memory_order_relaxed));
        DestroyNode(n);
        n = nxt;
        }
        if (owned_pool_) delete pool_;
    }

    SkipList(const SkipList&) = delete;
    SkipList& operator=(const SkipList&) = delete;

    bool Insert(const K& key, const V& value) {
        EpochManager::Guard guard(epoch_);
        std::array<Node*, kMaxLevelStatic> preds{};
        std::array<Node*, kMaxLevelStatic> succs{};
        while (true) {
        if (FindPosition(key, preds.data(), succs.data())) {
            succs[0]->value = value;
            return false;
        }
        int lvl = RandomLevel();
        Node* node = NewNode(key, value, lvl);
        for (int i = 0; i < lvl; ++i) node->next[i].store(succs[i], std::memory_order_relaxed);
        if (!Link(preds, succs, node, lvl)) {
            DestroyNode(node);
            continue;
        }
        return true;
        }
    }

    bool Erase(const K& key) {
        EpochManager::Guard guard(epoch_);
        std::array<Node*, kMaxLevelStatic> preds{};
        std::array<Node*, kMaxLevelStatic> succs{};
        Node* target = nullptr;
        while (true) {
        if (!FindPosition(key, preds.data(), succs.data())) return false;
        target = succs[0];
        for (int lvl = target->top - 1; lvl >= 1; --lvl) {
            Node* succ = target->next[lvl].load(std::memory_order_acquire);
            while (!Marked(succ)) {
            target->next[lvl].compare_exchange_weak(succ, Mark(succ), std::memory_order_acq_rel);
            }
        }
        Node* succ = target->next[0].load(std::memory_order_acquire);
        while (true) {
            if (Marked(succ)) break;
            if (target->next[0].compare_exchange_weak(succ, Mark(succ), std::memory_order_acq_rel)) {
            break;
            }
        }
        FindPosition(key, preds.data(), succs.data());
        RetireNode(target);
        return true;
        }
    }

    bool Find(const K& key, V* out = nullptr) {
        EpochManager::Guard guard(epoch_);
        std::array<Node*, kMaxLevelStatic> preds{};
        std::array<Node*, kMaxLevelStatic> succs{};
        if (FindPosition(key, preds.data(), succs.data())) {
        if (out) *out = succs[0]->value;
        return true;
        }
        return false;
    }

    bool Contains(const K& key) { return Find(key, nullptr); }

    class Iterator {
    public:
        explicit Iterator(SkipList* list) : list_(list), guard_(list->epoch_), cur_(nullptr) {}
        void Seek(const K& key) {
        std::array<Node*, kMaxLevelStatic> preds{};
        std::array<Node*, kMaxLevelStatic> succs{};
        list_->FindPosition(key, preds.data(), succs.data());
        cur_ = succs[0];
        }
        bool Valid() const { return cur_ != nullptr && !Marked(cur_); }
        void Next() {
        if (cur_) cur_ = Ref(cur_->next[0].load(std::memory_order_acquire));
        }
        const K& key() const { return cur_->key; }
        const V& value() const { return cur_->value; }

    private:
        SkipList* list_;
        EpochManager::Guard guard_;
        Node* cur_;
    };

    std::vector<std::pair<K, V>> Range(const K& l, const K& r, std::size_t limit = 0) {
        EpochManager::Guard guard(epoch_);
        std::vector<std::pair<K, V>> out;
        std::array<Node*, kMaxLevelStatic> preds{};
        std::array<Node*, kMaxLevelStatic> succs{};
        FindPosition(l, preds.data(), succs.data());
        Node* cur = succs[0];
        while (cur && !cmp_(r, cur->key)) {
        if (!Marked(cur)) out.emplace_back(cur->key, cur->value);
        if (limit && out.size() >= limit) break;
        cur = Ref(cur->next[0].load(std::memory_order_acquire));
        }
        return out;
    }

    int MaxLevel() const { return max_level_; }
};

template <typename K, typename V, typename Compare>
thread_local std::vector<typename SkipList<K, V, Compare>::Retired>
    SkipList<K, V, Compare>::retired_;

}  // namespace sl
