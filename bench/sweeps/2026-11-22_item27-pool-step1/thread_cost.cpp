// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 27, step 1: what does it cost to create and join a thread, against waking a parked
// one? run_batch creates min(threads, batch size) - 1 threads per batch; a pool wakes them.
// Prints microseconds per thread, the median of `rounds` rounds of `n` each.
//   clang++ -O3 -std=c++20 thread_cost.cpp -o thread_cost && ./thread_cost
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>

static double now_us() {
    return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

static double median(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

int main() {
    const int rounds = 21, n = 2000;
    std::atomic<long long> sink{0};
    // 1. One thread created and joined at a time (a batch of two nets: one extra thread).
    std::vector<double> one;
    for (int r = 0; r < rounds; ++r) {
        double t0 = now_us();
        for (int i = 0; i < n; ++i) {
            std::thread th([&] { sink.fetch_add(1, std::memory_order_relaxed); });
            th.join();
        }
        one.push_back((now_us() - t0) / n);
    }
    // 2. Seven created, then joined (a batch of eight nets), per thread.
    std::vector<double> seven;
    for (int r = 0; r < rounds; ++r) {
        double t0 = now_us();
        for (int i = 0; i < n / 7; ++i) {
            std::thread th[7];
            for (auto& t : th) t = std::thread([&] { sink.fetch_add(1, std::memory_order_relaxed); });
            for (auto& t : th) t.join();
        }
        seven.push_back((now_us() - t0) / (n / 7 * 7));
    }
    // 3. One parked worker woken by a condition variable and waited for, per round trip.
    std::mutex m;
    std::condition_variable wake, done;
    long long asked = 0, answered = 0;
    bool stop = false;
    std::thread worker([&] {
        std::unique_lock<std::mutex> lock(m);
        for (;;) {
            wake.wait(lock, [&] { return stop || asked > answered; });
            if (stop) return;
            sink.fetch_add(1, std::memory_order_relaxed);
            ++answered;
            done.notify_one();
        }
    });
    std::vector<double> parked;
    for (int r = 0; r < rounds; ++r) {
        double t0 = now_us();
        for (int i = 0; i < n; ++i) {
            std::unique_lock<std::mutex> lock(m);
            ++asked;
            wake.notify_one();
            done.wait(lock, [&] { return answered == asked; });
        }
        parked.push_back((now_us() - t0) / n);
    }
    {
        std::lock_guard<std::mutex> lock(m);
        stop = true;
    }
    wake.notify_one();
    worker.join();
    std::printf("{\"create_join_one_us\": %.2f, \"create_join_of_seven_us\": %.2f, \"wake_parked_round_trip_us\": %.2f, "
                "\"rounds\": %d, \"per_round\": %d, \"hardware_threads\": %u, \"sink\": %lld}\n",
                median(one), median(seven), median(parked), rounds, n, std::thread::hardware_concurrency(),
                sink.load());
    return 0;
}
