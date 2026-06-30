/**
 * @file test_lockfree.cpp
 * @brief Unit tests for lock-free data structures
 */

#include <trading/lockfree.hpp>
#include <iostream>
#include <cassert>
#include <thread>
#include <vector>
#include <atomic>

using namespace trading;

void test_spsc_queue_basic() {
    std::cout << "Testing SPSCQueue basic operations..." << std::endl;

    SPSCQueue<int, 16> queue;

    // Initially empty
    assert(queue.empty());
    assert(queue.size_approx() == 0);

    // Push items
    assert(queue.try_push(1));
    assert(queue.try_push(2));
    assert(queue.try_push(3));

    assert(!queue.empty());
    assert(queue.size_approx() == 3);

    // Pop items
    int value;
    assert(queue.try_pop(value));
    assert(value == 1);

    assert(queue.try_pop(value));
    assert(value == 2);

    assert(queue.try_pop(value));
    assert(value == 3);

    assert(queue.empty());
    assert(!queue.try_pop(value));

    std::cout << "  Basic operations passed!" << std::endl;
}

void test_spsc_queue_full() {
    std::cout << "Testing SPSCQueue full condition..." << std::endl;

    SPSCQueue<int, 8> queue; // Capacity is 7 (power of 2 minus 1)

    // Fill queue
    for (int i = 0; i < 7; ++i) {
        assert(queue.try_push(i));
    }

    // Should be full now
    assert(!queue.try_push(100));

    // Pop one and try again
    int value;
    assert(queue.try_pop(value));
    assert(queue.try_push(100));

    std::cout << "  Full condition passed!" << std::endl;
}

void test_spsc_queue_concurrent() {
    std::cout << "Testing SPSCQueue concurrent access..." << std::endl;

    SPSCQueue<uint64_t, 1024> queue;
    const uint64_t NUM_ITEMS = 100000;
    std::atomic<bool> producer_done{false};
    std::atomic<uint64_t> sum_produced{0};
    std::atomic<uint64_t> sum_consumed{0};

    // Producer thread
    std::thread producer([&]() {
        for (uint64_t i = 0; i < NUM_ITEMS; ++i) {
            while (!queue.try_push(i)) {
                std::this_thread::yield();
            }
            sum_produced.fetch_add(i);
        }
        producer_done.store(true);
    });

    // Consumer thread
    std::thread consumer([&]() {
        uint64_t value;
        uint64_t count = 0;
        while (count < NUM_ITEMS) {
            if (queue.try_pop(value)) {
                sum_consumed.fetch_add(value);
                count++;
            } else if (producer_done.load() && queue.empty()) {
                break;
            }
        }
    });

    producer.join();
    consumer.join();

    assert(sum_produced.load() == sum_consumed.load());
    assert(queue.empty());

    std::cout << "  Concurrent access passed!" << std::endl;
}

void test_mpsc_queue() {
    std::cout << "Testing MPSCQueue..." << std::endl;

    MPSCQueue<uint64_t, 1024> queue;
    const int NUM_PRODUCERS = 4;
    const uint64_t ITEMS_PER_PRODUCER = 10000;

    std::atomic<uint64_t> sum_produced{0};
    std::atomic<uint64_t> sum_consumed{0};
    std::atomic<int> producers_done{0};

    // Multiple producers
    std::vector<std::thread> producers;
    for (int p = 0; p < NUM_PRODUCERS; ++p) {
        producers.emplace_back([&, p]() {
            for (uint64_t i = 0; i < ITEMS_PER_PRODUCER; ++i) {
                uint64_t value = p * ITEMS_PER_PRODUCER + i;
                while (!queue.try_push(value)) {
                    std::this_thread::yield();
                }
                sum_produced.fetch_add(value);
            }
            producers_done.fetch_add(1);
        });
    }

    // Single consumer
    std::thread consumer([&]() {
        uint64_t value;
        uint64_t count = 0;
        const uint64_t total_items = NUM_PRODUCERS * ITEMS_PER_PRODUCER;

        while (count < total_items) {
            if (queue.try_pop(value)) {
                sum_consumed.fetch_add(value);
                count++;
            } else if (producers_done.load() == NUM_PRODUCERS) {
                // Drain remaining
                while (queue.try_pop(value)) {
                    sum_consumed.fetch_add(value);
                    count++;
                }
                if (count >= total_items) break;
            }
        }
    });

    for (auto& t : producers)
        t.join();
    consumer.join();

    assert(sum_produced.load() == sum_consumed.load());

    std::cout << "  MPSCQueue passed!" << std::endl;
}

void test_seqlock() {
    std::cout << "Testing SeqLock..." << std::endl;

    struct Data {
        int a = 0;
        int b = 0;
        int c = 0;
    };

    SeqLock<Data> lock;

    // Basic read/write
    Data d1{1, 2, 3};
    lock.write(d1);

    Data d2 = lock.read();
    assert(d2.a == 1);
    assert(d2.b == 2);
    assert(d2.c == 3);

    // Concurrent test
    const int NUM_WRITES = 10000;
    std::atomic<bool> writer_done{false};
    std::atomic<int> read_errors{0};

    std::thread writer([&]() {
        for (int i = 0; i < NUM_WRITES; ++i) {
            Data d{i, i, i}; // All fields should be equal
            lock.write(d);
        }
        writer_done.store(true);
    });

    std::thread reader([&]() {
        while (!writer_done.load()) {
            Data d = lock.read();
            if (d.a != d.b || d.b != d.c) {
                read_errors.fetch_add(1);
            }
        }
    });

    writer.join();
    reader.join();

    assert(read_errors.load() == 0);

    std::cout << "  SeqLock passed!" << std::endl;
}

void test_object_pool() {
    std::cout << "Testing ObjectPool..." << std::endl;

    struct TestObject {
        int value = 0;
    };

    ObjectPool<TestObject, 10> pool;

    // Acquire all
    std::vector<TestObject*> objects;
    for (int i = 0; i < 10; ++i) {
        auto* obj = pool.acquire();
        assert(obj != nullptr);
        obj->value = i;
        objects.push_back(obj);
    }

    // Pool should be exhausted
    assert(pool.acquire() == nullptr);

    // Release some
    pool.release(objects[0]);
    pool.release(objects[1]);

    // Should be able to acquire again
    auto* obj1 = pool.acquire();
    auto* obj2 = pool.acquire();
    assert(obj1 != nullptr);
    assert(obj2 != nullptr);

    // Still exhausted
    assert(pool.acquire() == nullptr);

    // Ownership check
    TestObject external;
    assert(!pool.owns(&external));
    assert(pool.owns(obj1));

    std::cout << "  ObjectPool passed!" << std::endl;
}

void test_padded_atomic() {
    std::cout << "Testing PaddedAtomic..." << std::endl;

    PaddedAtomic<int> a(0);
    PaddedAtomic<int> b(0);

    // Check alignment
    assert(sizeof(PaddedAtomic<int>) == CACHE_LINE);

    // Basic operations
    assert(a.load() == 0);
    a.store(42);
    assert(a.load() == 42);

    int old = a.exchange(100);
    assert(old == 42);
    assert(a.load() == 100);

    int expected = 100;
    assert(a.compare_exchange_weak(expected, 200));
    assert(a.load() == 200);

    expected = 999;
    assert(!a.compare_exchange_weak(expected, 300));
    assert(expected == 200);

    std::cout << "  PaddedAtomic passed!" << std::endl;
}

int main() {
    std::cout << "=== Lock-Free Data Structure Tests ===" << std::endl << std::endl;

    test_spsc_queue_basic();
    test_spsc_queue_full();
    test_spsc_queue_concurrent();
    test_mpsc_queue();
    test_seqlock();
    test_object_pool();
    test_padded_atomic();

    std::cout << std::endl << "All tests passed!" << std::endl;
    return 0;
}
