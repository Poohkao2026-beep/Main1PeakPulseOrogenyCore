#include "peak_pulse/ring_buffer.hpp"

#include <array>
#include <atomic>
#include <barrier>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

namespace {
constexpr std::uint64_t salt = 0xd3b226a14f73c5e9ULL;

struct Payload {
  std::size_t id;
  std::uint64_t stamp;
  std::atomic<unsigned>* destruction;
  Payload(std::size_t id_, std::atomic<unsigned>& destruction_) noexcept
      : id(id_), stamp(static_cast<std::uint64_t>(id_) ^ salt),
        destruction(&destruction_) {}
  Payload(const Payload&) = delete;
  Payload(Payload&& other) noexcept
      : id(other.id), stamp(other.stamp),
        destruction(std::exchange(other.destruction, nullptr)) {}
  ~Payload() {
    if (destruction) destruction->fetch_add(1, std::memory_order_relaxed);
  }
};

template<std::size_t Capacity, std::size_t Producers, std::size_t Consumers>
bool run_case() {
  constexpr std::size_t per_producer = 16384;
  constexpr std::size_t total = Producers * per_producer;
  auto seen = std::make_unique<std::atomic<unsigned>[]>(total);
  auto destroyed = std::make_unique<std::atomic<unsigned>[]>(total + 2);
  peak_pulse::MpmcRingBuffer<Payload, Capacity> queue;
  std::barrier start(static_cast<std::ptrdiff_t>(Producers + Consumers + 1));
  std::atomic<bool> failed{false};
  std::atomic<std::size_t> received{0};
  std::atomic<std::size_t> rejected{0};
  std::vector<std::thread> threads;
  threads.reserve(Producers + Consumers);
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30);
  auto stop = [&] {
    if (std::chrono::steady_clock::now() > until)
      failed.store(true, std::memory_order_relaxed);
    return failed.load(std::memory_order_relaxed);
  };
  for (std::size_t p = 0; p < Producers; ++p) {
    threads.emplace_back([&, p] {
      start.arrive_and_wait();
      peak_pulse::YieldBackoff backoff;
      for (std::size_t seq = 0; seq < per_producer && !stop(); ++seq) {
        const auto id = p * per_producer + seq;
        Payload item(id, destroyed[id]);
        for (;;) {
          if (queue.try_push(std::move(item))) break;
          if (!item.destruction || item.id != id || item.stamp != (id ^ salt)) {
            failed.store(true, std::memory_order_relaxed);
            return;
          }
          rejected.fetch_add(1, std::memory_order_relaxed);
          if (stop()) return;
          backoff.pause();
        }
        if (item.destruction) failed.store(true, std::memory_order_relaxed);
      }
    });
  }
  for (std::size_t c = 0; c < Consumers; ++c) {
    threads.emplace_back([&] {
      std::array<std::size_t, Producers> next{};
      start.arrive_and_wait();
      peak_pulse::YieldBackoff backoff;
      while (received.load(std::memory_order_relaxed) < total && !stop()) {
        auto item = queue.try_pop();
        if (!item) {
          backoff.pause();
          continue;
        }
        const auto id = item->id;
        if (id >= total || item->stamp != (id ^ salt) ||
            item->destruction != &destroyed[id] ||
            seen[id].fetch_add(1, std::memory_order_relaxed) != 0) {
          failed.store(true, std::memory_order_relaxed);
          return;
        }
        if constexpr (Consumers == 1) {
          if (next[id / per_producer]++ != id % per_producer) {
            failed.store(true, std::memory_order_relaxed);
            return;
          }
        }
        received.fetch_add(1, std::memory_order_relaxed);
      }
    });
  }
  start.arrive_and_wait();
  for (auto& thread : threads) thread.join();
  if (failed || received.load() != total || queue.try_pop()) {
    std::cerr << "FAIL capacity=" << Capacity << ' ' << Producers << 'P'
              << Consumers << "C received=" << received.load() << '/' << total << '\n';
    return false;
  }
  for (std::size_t id = 0; id < total; ++id) {
    if (seen[id].load() != 1 || destroyed[id].load() != 1) {
      std::cerr << "FAIL delivery or destruction count for id " << id << '\n';
      return false;
    }
  }
  // The last two tokens stay in a separate queue until its destructor. The
  // threads above are quiescent and own none of these tokens.
  {
    peak_pulse::MpmcRingBuffer<Payload, Capacity> tail;
    for (std::size_t id = total; id < total + 2; ++id) {
      Payload item(id, destroyed[id]);
      if (!tail.try_push(std::move(item)) || item.destruction) return false;
    }
    if (destroyed[total].load() || destroyed[total + 1].load()) return false;
  }
  if (destroyed[total].load() != 1 || destroyed[total + 1].load() != 1) return false;
  std::cout << "PASS capacity=" << Capacity << ' ' << Producers << 'P'
            << Consumers << "C exact-delivery/lifetime=" << total
            << " rejected-full-attempts=" << rejected.load() << '\n';
  return true;
}
}

int main() {
  const bool mpsc = run_case<2, 2, 1>();
  const bool spmc = run_case<2, 1, 2>();
  const bool mpmc_small = run_case<2, 2, 2>();
  const bool mpmc_wide = run_case<4, 4, 4>();
  return mpsc && spmc && mpmc_small && mpmc_wide ? 0 : 1;
}
