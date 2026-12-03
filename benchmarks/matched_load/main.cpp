#include <peak_pulse/ring_buffer.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <barrier>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <mutex>
#include <optional>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
constexpr std::size_t workers = 4;
constexpr std::size_t capacity = 1024;

struct Record {
  std::size_t id;
  Clock::time_point scheduled;
};

class MutexArray {
  std::mutex mutex_;
  std::array<Record, capacity> slots_{};
  std::size_t read_ = 0, size_ = 0;
 public:
  bool try_push(Record item) {
    std::lock_guard lock(mutex_);
    if (size_ == capacity) return false;
    slots_[(read_ + size_) % capacity] = item;
    ++size_;
    return true;
  }
  std::optional<Record> try_pop() {
    std::lock_guard lock(mutex_);
    if (size_ == 0) return std::nullopt;
    const Record record = slots_[read_];
    read_ = (read_ + 1) % capacity;
    --size_;
    return record;
  }
};

template <class Queue>
bool sample(std::string_view label, std::size_t rate, std::size_t per_worker,
            int repetition) {
  Queue queue;
  const std::size_t total = per_worker * workers;
  std::vector<std::atomic_bool> seen(total);
  std::vector<std::uint64_t> latency(total);
  std::atomic_size_t delivered{0}, retries{0};
  std::atomic_bool bad{false};
  Clock::time_point start, cutoff;
  std::barrier sync(static_cast<std::ptrdiff_t>(2 * workers), [&]() noexcept {
    start = Clock::now() + std::chrono::milliseconds{10};
    cutoff = start + std::chrono::seconds{10};
  });

  std::vector<std::jthread> threads;
  threads.reserve(2 * workers);
  for (std::size_t worker = 0; worker < workers; ++worker) {
    threads.emplace_back([&, worker] {
      std::size_t own_retries = 0;
      sync.arrive_and_wait();
      for (std::size_t i = 0; i < per_worker && !bad.load(); ++i) {
        const std::size_t id = i * workers + worker;
        const auto ns = (1'000'000'000ULL * id) / rate;
        Record record{id, start + std::chrono::nanoseconds(ns)};
        while (Clock::now() < record.scheduled) std::this_thread::yield();
        while (!queue.try_push(std::move(record))) {
          ++own_retries;
          if (bad.load() || Clock::now() >= cutoff) {
            bad.store(true);
            return;
          }
          std::this_thread::yield();
        }
      }
      retries.fetch_add(own_retries);
    });
  }
  for (std::size_t i = 0; i < workers; ++i) {
    threads.emplace_back([&] {
      sync.arrive_and_wait();
      while (!bad.load() && delivered.load() < total) {
        if (const auto record = queue.try_pop()) {
          const auto completed = Clock::now();
          if (record->id >= total || seen[record->id].exchange(true) ||
              completed < record->scheduled) {
            bad.store(true);
            return;
          }
          latency[record->id] = static_cast<std::uint64_t>(
              std::chrono::duration_cast<std::chrono::nanoseconds>(
                  completed - record->scheduled).count());
          delivered.fetch_add(1);
        } else if (Clock::now() >= cutoff) {
          bad.store(true);
          return;
        } else {
          std::this_thread::yield();
        }
      }
    });
  }
  for (auto& thread : threads) thread.join();
  if (bad.load() || delivered.load() != total ||
      !std::all_of(seen.begin(), seen.end(), [](const auto& a){return a.load();})) {
    std::cerr << "Invalid repetition for " << label << ": count, duplicate, or timeout\n";
    return false;
  }

  std::sort(latency.begin(), latency.end());
  const auto percentile = [&](std::size_t p) {
    return latency[(total * p + 99) / 100 - 1];
  };
  std::cout << rate << ',' << repetition << ',' << label << ',' << total << ','
            << percentile(50) << ',' << percentile(95) << ',' << percentile(99)
            << ',' << latency.back() << ',' << retries.load() << '\n';
  return true;
}
}

int main(int argc, char** argv) {
  std::size_t rate = 100'000;
  if (argc > 2) return 2;
  if (argc == 2) {
    const std::string_view arg{argv[1]};
    const char* const end = arg.data() + arg.size();
    const auto r = std::from_chars(arg.data(), end, rate);
    if (r.ec != std::errc{} || r.ptr != end || rate < 10'000 || rate > 2'000'000) {
      std::cerr << "Expected one offered rate, 10000 to 2000000 items/s\n";
      return 2;
    }
  }
  const std::size_t count = rate / (2 * workers);
  std::cout << "offered_items_per_second,repetition,queue,validated_items,p50_ns,p95_ns,p99_ns,max_ns,push_retries\n";
  for (int repetition = 1; repetition <= 3; ++repetition) {
    const auto ring = [&] {
      return sample<peak_pulse::MpmcRingBuffer<Record, capacity>>(
          "peakpulse", rate, count, repetition);
    };
    const auto mutex = [&] {
      return sample<MutexArray>("mutex_array", rate, count, repetition);
    };
    if (!(repetition % 2 ? ring() && mutex() : mutex() && ring())) return 1;
  }
}
