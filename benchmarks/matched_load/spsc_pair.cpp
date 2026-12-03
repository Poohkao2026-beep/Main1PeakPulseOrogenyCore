#include <peak_pulse/ring_buffer.hpp>
#include <peak_pulse/spsc_ring_buffer.hpp>

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <semaphore>
#include <thread>

namespace {
using Clock = std::chrono::steady_clock;
using Id = std::uint64_t;
constexpr std::size_t capacity = 1024;

class Multi {
  peak_pulse::MpmcRingBuffer<Id, capacity> queue_;

 public:
  bool try_push(Id id) noexcept { return queue_.try_push(id); }
  bool try_pop(Id& out) noexcept {
    if (const auto item = queue_.try_pop()) {
      out = *item;
      return true;
    }
    return false;
  }
};

template <class Queue>
bool run(const char* name, int sample, Id count) {
  Queue queue;
  std::binary_semaphore ready{0}, begin{0};
  std::jthread producer([&] {
    ready.release();
    begin.acquire();
    for (Id i = 0; i < count; ++i) {
      while (!queue.try_push(i)) std::this_thread::yield();
    }
  });
  ready.acquire();
  Id item{};
  bool valid = true;
  const auto start = Clock::now();
  begin.release();
  for (Id i = 0; i < count; ++i) {
    while (!queue.try_pop(item)) std::this_thread::yield();
    valid = (i == item) && valid;
  }
  const auto stop = Clock::now();
  producer.join();
  const std::chrono::duration<double> elapsed = stop - start;
  if (sample >= 0) {
    std::cout << sample << ',' << name << ',' << capacity << ',' << count << ','
              << elapsed.count() << ',' << static_cast<double>(count) / elapsed.count()
              << ',' << (valid ? "yes" : "no") << '\n';
  }
  return valid && !queue.try_pop(item);
}
}  // namespace

int main() {
  using Single = peak_pulse::SpscRingBuffer<Id, capacity>;
  if (!run<Single>("spsc", -1, 200'000) || !run<Multi>("mpmc", -1, 200'000))
    return EXIT_FAILURE;
  std::cout << "sample,queue,capacity,items,seconds,items_per_second,ordered\n";
  for (int i = 0; i < 7; ++i) {
    constexpr Id count = 10'000'000;
    const bool okay = (i % 2 == 0)
        ? (run<Single>("spsc", i, count) && run<Multi>("mpmc", i, count))
        : (run<Multi>("mpmc", i, count) && run<Single>("spsc", i, count));
    if (!okay) return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
