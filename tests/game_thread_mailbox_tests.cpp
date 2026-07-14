#include "game_thread_mailbox.hpp"
#include <iostream>
#include <atomic>
#include <thread>
#include <vector>

namespace {

int failures = 0;

void check(bool condition, const char* expression, int line) {
    if (condition) return;
    std::cerr << "line " << line << ": check failed: " << expression << '\n';
    ++failures;
}

#define CHECK(expression) check(static_cast<bool>(expression), #expression, __LINE__)

void test_basic_enqueue_and_drain() {
    auto& mailbox = GameThreadMailbox::instance();
    mailbox.clear();
    CHECK(mailbox.size() == 0);

    std::atomic<int> counter{0};
    bool run1 = false;
    bool run2 = false;

    CHECK(mailbox.enqueue([&run1, &counter]() {
        run1 = true;
        counter.fetch_add(1);
    }));

    CHECK(mailbox.enqueue([&run2, &counter]() {
        run2 = true;
        counter.fetch_add(1);
    }));

    CHECK(mailbox.size() == 2);

    mailbox.drain_and_execute();

    CHECK(run1);
    CHECK(run2);
    CHECK(counter.load() == 2);
    CHECK(mailbox.size() == 0);
}

void test_clear() {
    auto& mailbox = GameThreadMailbox::instance();
    mailbox.clear();

    CHECK(mailbox.enqueue([]() {}));
    CHECK(mailbox.enqueue([]() {}));
    CHECK(mailbox.size() == 2);

    mailbox.clear();
    CHECK(mailbox.size() == 0);
}

void test_limit() {
    auto& mailbox = GameThreadMailbox::instance();
    mailbox.clear();

    for (std::size_t i = 0; i < 256; ++i) {
        CHECK(mailbox.enqueue([]() {}));
    }
    CHECK(mailbox.size() == 256);

    // 257th item should fail to enqueue
    CHECK(!mailbox.enqueue([]() {}));
    CHECK(mailbox.size() == 256);

    mailbox.clear();
}

void test_exceptions_caught() {
    auto& mailbox = GameThreadMailbox::instance();
    mailbox.clear();

    bool executed_after_exception = false;

    CHECK(mailbox.enqueue([]() {
        throw std::runtime_error("test exception");
    }));

    CHECK(mailbox.enqueue([&executed_after_exception]() {
        executed_after_exception = true;
    }));

    // Should not throw, and should execute the subsequent task
    try {
        mailbox.drain_and_execute();
    } catch (...) {
        CHECK(false && "Exception propagated from mailbox.drain_and_execute()");
    }

    CHECK(executed_after_exception);
}

void test_thread_safety() {
    auto& mailbox = GameThreadMailbox::instance();
    mailbox.clear();

    std::atomic<int> success_count{0};
    constexpr int kNumThreads = 4;
    constexpr int kTasksPerThread = 50;

    std::vector<std::thread> threads;
    threads.reserve(kNumThreads);

    for (int t = 0; t < kNumThreads; ++t) {
        threads.emplace_back([&mailbox, &success_count]() {
            for (int i = 0; i < kTasksPerThread; ++i) {
                if (mailbox.enqueue([&success_count]() {
                    success_count.fetch_add(1);
                })) {
                    // Do nothing
                }
            }
        });
    }

    for (auto& th : threads) {
        th.join();
    }

    const std::size_t expected_size = kNumThreads * kTasksPerThread;
    CHECK(mailbox.size() == expected_size);

    mailbox.drain_and_execute();
    CHECK(success_count.load() == static_cast<int>(expected_size));
    CHECK(mailbox.size() == 0);
}

}  // namespace

int main() {
    test_basic_enqueue_and_drain();
    test_clear();
    test_limit();
    test_exceptions_caught();
    test_thread_safety();

    if (failures != 0) {
        std::cerr << failures << " game thread mailbox test(s) failed\n";
        return 1;
    }
    std::cout << "game thread mailbox tests passed\n";
    return 0;
}
