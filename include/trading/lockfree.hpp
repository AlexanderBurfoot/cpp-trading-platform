#pragma once

/**
 * @file lockfree.hpp
 * @brief Lock-free data structures for inter-component communication
 * 
 * These data structures enable high-performance communication between
 * components without the latency spikes caused by mutex contention.
 * 
 * Key implementations:
 * - SPSCQueue: Single-producer single-consumer queue (lowest latency)
 * - MPSCQueue: Multi-producer single-consumer queue
 * - SeqLock: Sequence lock for read-heavy scenarios
 */

#ifndef TRADING_LOCKFREE_HPP
#define TRADING_LOCKFREE_HPP

#include <atomic>
#include <array>
#include <cstddef>
#include <new>
#include <optional>
#include <type_traits>

namespace trading {

//=============================================================================
// Cache Line Constants
//=============================================================================

/// Prevent false sharing by padding to cache line boundaries
constexpr size_t CACHE_LINE = 64;

/// Padding bytes to fill a cache line
template<size_t Size> struct CacheLinePad {
    char padding[CACHE_LINE - (Size % CACHE_LINE)];
};

template<> struct CacheLinePad<0> {};

//=============================================================================
// SPSC Queue (Single Producer, Single Consumer)
//=============================================================================

/**
 * @brief Lock-free single-producer single-consumer bounded queue
 * 
 * This is the highest-performance queue implementation, suitable for
 * the critical path where one thread produces and one consumes.
 * 
 * Performance characteristics:
 * - Push: O(1), wait-free
 * - Pop: O(1), wait-free
 * - No memory allocation after construction
 * - No false sharing between producer and consumer
 * 
 * @tparam T Element type (must be trivially copyable for best performance)
 * @tparam Capacity Queue capacity (must be power of 2)
 */
template<typename T, size_t Capacity> class SPSCQueue {
    static_assert((Capacity & (Capacity - 1)) == 0, "Capacity must be a power of 2");
    static_assert(Capacity >= 2, "Capacity must be at least 2");

public:
    SPSCQueue() noexcept : head_(0), tail_(0) {
        // Initialize buffer
        for (size_t i = 0; i < Capacity; ++i) {
            new (&buffer_[i]) T();
        }
    }

    ~SPSCQueue() {
        // Destroy any remaining elements
        while (!empty()) {
            T item;
            try_pop(item);
        }
    }

    // Non-copyable, non-movable
    SPSCQueue(const SPSCQueue&) = delete;
    SPSCQueue& operator=(const SPSCQueue&) = delete;
    SPSCQueue(SPSCQueue&&) = delete;
    SPSCQueue& operator=(SPSCQueue&&) = delete;

    /**
     * @brief Try to push an item (producer only)
     * @param item Item to push
     * @return true if successful, false if queue is full
     */
    bool try_push(const T& item) noexcept {
        const size_t head = head_.load(std::memory_order_relaxed);
        const size_t next_head = increment(head);

        // Check if full (next_head would catch up to tail)
        if (next_head == tail_.load(std::memory_order_acquire)) {
            return false;
        }

        // Store item
        buffer_[head] = item;

        // Publish (make visible to consumer)
        head_.store(next_head, std::memory_order_release);
        return true;
    }

    /**
     * @brief Try to push an item with move semantics
     */
    bool try_push(T&& item) noexcept {
        const size_t head = head_.load(std::memory_order_relaxed);
        const size_t next_head = increment(head);

        if (next_head == tail_.load(std::memory_order_acquire)) {
            return false;
        }

        buffer_[head] = std::move(item);
        head_.store(next_head, std::memory_order_release);
        return true;
    }

    /**
     * @brief Construct item in-place
     */
    template<typename... Args> bool try_emplace(Args&&... args) noexcept {
        const size_t head = head_.load(std::memory_order_relaxed);
        const size_t next_head = increment(head);

        if (next_head == tail_.load(std::memory_order_acquire)) {
            return false;
        }

        new (&buffer_[head]) T(std::forward<Args>(args)...);
        head_.store(next_head, std::memory_order_release);
        return true;
    }

    /**
     * @brief Try to pop an item (consumer only)
     * @param item Output parameter for popped item
     * @return true if successful, false if queue is empty
     */
    bool try_pop(T& item) noexcept {
        const size_t tail = tail_.load(std::memory_order_relaxed);

        // Check if empty
        if (tail == head_.load(std::memory_order_acquire)) {
            return false;
        }

        // Load item
        item = std::move(buffer_[tail]);

        // Advance tail (make slot available to producer)
        tail_.store(increment(tail), std::memory_order_release);
        return true;
    }

    /**
     * @brief Peek at front item without removing
     */
    std::optional<T> peek() const noexcept {
        const size_t tail = tail_.load(std::memory_order_relaxed);

        if (tail == head_.load(std::memory_order_acquire)) {
            return std::nullopt;
        }

        return buffer_[tail];
    }

    /**
     * @brief Check if queue is empty
     */
    bool empty() const noexcept {
        return head_.load(std::memory_order_acquire) == tail_.load(std::memory_order_acquire);
    }

    /**
     * @brief Get approximate size (may be stale)
     */
    size_t size_approx() const noexcept {
        const size_t head = head_.load(std::memory_order_acquire);
        const size_t tail = tail_.load(std::memory_order_acquire);
        return (head - tail) & MASK;
    }

    /**
     * @brief Get capacity
     */
    static constexpr size_t capacity() noexcept {
        return Capacity - 1; // One slot always empty
    }

private:
    static constexpr size_t MASK = Capacity - 1;

    static size_t increment(size_t index) noexcept { return (index + 1) & MASK; }

    // Aligned and padded to prevent false sharing
    alignas(CACHE_LINE) std::atomic<size_t> head_;
    char pad1_[CACHE_LINE - sizeof(std::atomic<size_t>)];

    alignas(CACHE_LINE) std::atomic<size_t> tail_;
    char pad2_[CACHE_LINE - sizeof(std::atomic<size_t>)];

    alignas(CACHE_LINE) std::array<T, Capacity> buffer_;
};

//=============================================================================
// MPSC Queue (Multi Producer, Single Consumer)
//=============================================================================

/**
 * @brief Lock-free multi-producer single-consumer queue
 * 
 * Allows multiple threads to push concurrently, with a single consumer.
 * Slightly higher overhead than SPSC due to CAS operations on push.
 * 
 * @tparam T Element type
 * @tparam Capacity Queue capacity (must be power of 2)
 */
template<typename T, size_t Capacity> class MPSCQueue {
    static_assert((Capacity & (Capacity - 1)) == 0, "Capacity must be a power of 2");

public:
    MPSCQueue() noexcept : head_(0), tail_(0) {
        for (size_t i = 0; i < Capacity; ++i) {
            sequence_[i].store(i, std::memory_order_relaxed);
        }
    }

    /**
     * @brief Push item (can be called from multiple threads)
     */
    bool try_push(const T& item) noexcept {
        size_t head;
        size_t seq;

        do {
            head = head_.load(std::memory_order_relaxed);
            seq = sequence_[head & MASK].load(std::memory_order_acquire);

            if (static_cast<int64_t>(seq - head) < 0) {
                return false; // Full
            }

            if (seq != head) {
                continue; // Another producer is writing here
            }

        } while (!head_.compare_exchange_weak(head, head + 1, std::memory_order_relaxed,
                                              std::memory_order_relaxed));

        buffer_[head & MASK] = item;
        sequence_[head & MASK].store(head + 1, std::memory_order_release);
        return true;
    }

    /**
     * @brief Pop item (single consumer only)
     */
    bool try_pop(T& item) noexcept {
        const size_t tail = tail_.load(std::memory_order_relaxed);
        const size_t seq = sequence_[tail & MASK].load(std::memory_order_acquire);

        if (static_cast<int64_t>(seq - (tail + 1)) < 0) {
            return false; // Empty or producer hasn't finished writing
        }

        item = std::move(buffer_[tail & MASK]);
        sequence_[tail & MASK].store(tail + Capacity, std::memory_order_release);
        tail_.store(tail + 1, std::memory_order_relaxed);
        return true;
    }

    bool empty() const noexcept {
        const size_t tail = tail_.load(std::memory_order_acquire);
        const size_t seq = sequence_[tail & MASK].load(std::memory_order_acquire);
        return static_cast<int64_t>(seq - (tail + 1)) < 0;
    }

private:
    static constexpr size_t MASK = Capacity - 1;

    alignas(CACHE_LINE) std::atomic<size_t> head_;
    alignas(CACHE_LINE) std::atomic<size_t> tail_;
    alignas(CACHE_LINE) std::array<T, Capacity> buffer_;
    alignas(CACHE_LINE) std::array<std::atomic<size_t>, Capacity> sequence_;
};

//=============================================================================
// Sequence Lock (SeqLock)
//=============================================================================

/**
 * @brief Sequence lock for read-heavy data sharing
 * 
 * Optimal for scenarios with:
 * - One writer, many readers
 * - Small data (fits in cache line)
 * - Reads much more frequent than writes
 * 
 * Writers never block. Readers retry if they detect a concurrent write.
 * 
 * @tparam T Data type to protect
 */
template<typename T> class SeqLock {
public:
    SeqLock() noexcept : sequence_(0), data_() {}

    explicit SeqLock(const T& initial) noexcept : sequence_(0), data_(initial) {}

    /**
     * @brief Write data (single writer only)
     */
    void write(const T& value) noexcept {
        // Increment to odd (signals write in progress)
        sequence_.fetch_add(1, std::memory_order_release);

        // Memory barrier
        std::atomic_thread_fence(std::memory_order_acquire);

        data_ = value;

        // Memory barrier
        std::atomic_thread_fence(std::memory_order_release);

        // Increment to even (signals write complete)
        sequence_.fetch_add(1, std::memory_order_release);
    }

    /**
     * @brief Read data (safe for concurrent readers)
     * @return Copy of the data
     */
    T read() const noexcept {
        T result;
        uint64_t seq1, seq2;

        do {
            // Read sequence (must be even = no write in progress)
            do {
                seq1 = sequence_.load(std::memory_order_acquire);
            } while (seq1 & 1);

            // Copy data
            result = data_;

            // Memory barrier
            std::atomic_thread_fence(std::memory_order_acquire);

            // Re-read sequence (must match and be even)
            seq2 = sequence_.load(std::memory_order_acquire);

        } while (seq1 != seq2);

        return result;
    }

    /**
     * @brief Try to read with bounded retries
     */
    std::optional<T> try_read(int max_attempts = 10) const noexcept {
        T result;

        for (int attempt = 0; attempt < max_attempts; ++attempt) {
            uint64_t seq1 = sequence_.load(std::memory_order_acquire);

            if (seq1 & 1) continue; // Write in progress

            result = data_;
            std::atomic_thread_fence(std::memory_order_acquire);

            uint64_t seq2 = sequence_.load(std::memory_order_acquire);

            if (seq1 == seq2) {
                return result;
            }
        }

        return std::nullopt;
    }

private:
    alignas(CACHE_LINE) std::atomic<uint64_t> sequence_;
    T data_;
};

//=============================================================================
// Atomic Value with Padding
//=============================================================================

/**
 * @brief Cache-line padded atomic value
 * 
 * Prevents false sharing when multiple atomics are used together.
 */
template<typename T> struct alignas(CACHE_LINE) PaddedAtomic {
    std::atomic<T> value;
    char padding[CACHE_LINE - sizeof(std::atomic<T>)];

    PaddedAtomic() noexcept : value(T{}) {}
    explicit PaddedAtomic(T initial) noexcept : value(initial) {}

    T load(std::memory_order order = std::memory_order_seq_cst) const noexcept {
        return value.load(order);
    }

    void store(T desired, std::memory_order order = std::memory_order_seq_cst) noexcept {
        value.store(desired, order);
    }

    T exchange(T desired, std::memory_order order = std::memory_order_seq_cst) noexcept {
        return value.exchange(desired, order);
    }

    bool compare_exchange_weak(T& expected, T desired,
                               std::memory_order success = std::memory_order_seq_cst,
                               std::memory_order failure = std::memory_order_seq_cst) noexcept {
        return value.compare_exchange_weak(expected, desired, success, failure);
    }

    T fetch_add(T arg, std::memory_order order = std::memory_order_seq_cst) noexcept {
        return value.fetch_add(arg, order);
    }
};

//=============================================================================
// Simple Object Pool
//=============================================================================

/**
 * @brief Lock-free object pool for avoiding malloc in hot path
 * 
 * Pre-allocates objects that can be acquired and released without
 * heap allocation.
 */
template<typename T, size_t PoolSize> class ObjectPool {
public:
    ObjectPool() noexcept : free_head_(0) {
        // Initialize free list
        for (size_t i = 0; i < PoolSize - 1; ++i) {
            next_[i].store(i + 1, std::memory_order_relaxed);
        }
        next_[PoolSize - 1].store(INVALID, std::memory_order_relaxed);
    }

    /**
     * @brief Acquire an object from the pool
     * @return Pointer to object, or nullptr if pool exhausted
     */
    T* acquire() noexcept {
        size_t head = free_head_.load(std::memory_order_acquire);

        while (head != INVALID) {
            size_t next = next_[head].load(std::memory_order_relaxed);

            if (free_head_.compare_exchange_weak(head, next, std::memory_order_release,
                                                 std::memory_order_acquire)) {
                return &objects_[head];
            }
        }

        return nullptr;
    }

    /**
     * @brief Release an object back to the pool
     */
    void release(T* obj) noexcept {
        if (!obj) return;

        size_t index = obj - objects_.data();
        if (index >= PoolSize) return; // Invalid pointer

        size_t head = free_head_.load(std::memory_order_relaxed);

        do {
            next_[index].store(head, std::memory_order_relaxed);
        } while (!free_head_.compare_exchange_weak(head, index, std::memory_order_release,
                                                   std::memory_order_relaxed));
    }

    /**
     * @brief Check if an object belongs to this pool
     */
    bool owns(const T* obj) const noexcept {
        return obj >= objects_.data() && obj < objects_.data() + PoolSize;
    }

private:
    static constexpr size_t INVALID = ~size_t(0);

    alignas(CACHE_LINE) std::array<T, PoolSize> objects_;
    alignas(CACHE_LINE) std::array<std::atomic<size_t>, PoolSize> next_;
    alignas(CACHE_LINE) std::atomic<size_t> free_head_;
};

} // namespace trading

#endif // TRADING_LOCKFREE_HPP
