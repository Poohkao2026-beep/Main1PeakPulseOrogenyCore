// Stops the process if anything allocates on the heap after the guard is
// armed. The queues promise no allocation on push or pop; this checks the
// promise for both queues across real threads, under -O3 or any other flags.
//
// Threads, queues and buffers are all created first, then the guard is armed,
// then the workers run push and pop to completion, then it is disarmed before
// anything is joined or printed. Build with -DPEAK_PULSE_ALLOC_GUARD_SELF_TEST
// to allocate inside the armed window on purpose; that build must abort
// (ctest WILL_FAIL), which shows the guard is live.
#include <peak_pulse/ring_buffer.hpp>
#include <peak_pulse/spsc_ring_buffer.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <thread>
#include <vector>

namespace {
std::atomic<bool> armed{false};
std::atomic<std::uint64_t> armed_allocations{0};

[[noreturn]] void refuse(std::size_t size) {
  // No iostream here: it may allocate. fputs to stderr does not.
  std::fprintf(stderr, "alloc_guard: heap allocation of %zu bytes after initialisation\n", size);
  // _Exit, not abort: it stops the process at once just the same, and a
  // plain exit status lets ctest's WILL_FAIL check the self-test build.
  std::_Exit(3);
}

void* allocate(std::size_t size) {
  if (armed.load(std::memory_order_relaxed)) {
    armed_allocations.fetch_add(1, std::memory_order_relaxed);
    refuse(size);
  }
  if (void* p = std::malloc(size == 0 ? 1 : size)) return p;
  throw std::bad_alloc();
}
}  // namespace

void* operator new(std::size_t size) { return allocate(size); }
void* operator new[](std::size_t size) { return allocate(size); }
void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
  if (armed.load(std::memory_order_relaxed)) refuse(size);
  return std::malloc(size == 0 ? 1 : size);
}
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept {
  if (armed.load(std::memory_order_relaxed)) refuse(size);
  return std::malloc(size == 0 ? 1 : size);
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace {
constexpr std::uint64_t kItems = 2'000'000;

struct Item {
  std::uint64_t value;
};

// Every worker waits on this flag, so no worker touches a queue until the
// guard is armed and all threads exist.
std::atomic<int> phase{0};  // 0 wait, 1 run
std::atomic<int> finished{0};

void wait_for_start() {
  while (phase.load(std::memory_order_acquire) == 0) std::this_thread::yield();
}
}  // namespace

int main() {
  static peak_pulse::SpscRingBuffer<Item, 1024> spsc;
  static peak_pulse::MpmcRingBuffer<Item, 1024> mpmc;
  std::atomic<std::uint64_t> spsc_sum{0}, mpmc_sum{0};
  std::atomic<bool> ok{true};

  std::vector<std::thread> threads;
  threads.reserve(6);
  threads.emplace_back([&] {
    wait_for_start();
    peak_pulse::SpinBackoff spin;
    for (std::uint64_t i = 1; i <= kItems; ++i)
      while (!spsc.try_push(Item{i})) spin.pause();
    finished.fetch_add(1);
  });
  threads.emplace_back([&] {
    wait_for_start();
    peak_pulse::SpinBackoff spin;
    Item out{};
    std::uint64_t sum = 0;
    for (std::uint64_t i = 1; i <= kItems; ++i) {
      while (!spsc.try_pop(out)) spin.pause();
      if (out.value != i) ok.store(false);
      sum += out.value;
    }
#if defined(PEAK_PULSE_ALLOC_GUARD_SELF_TEST)
    // Deliberate allocation inside the armed window. A new-expression paired
    // with delete may be removed by the compiler ([expr.new]), and Clang at
    // -O2 does remove it, so the guard never saw it on macOS. A direct call to
    // the global allocation function may not be removed.
    void* raw = ::operator new(sizeof(std::uint64_t));
    auto* leak = new (raw) std::uint64_t(sum);
    sum = *leak;
    ::operator delete(raw);
#endif
    spsc_sum.store(sum);
    finished.fetch_add(1);
  });
  for (int p = 0; p < 2; ++p) {
    threads.emplace_back([&, p] {
      wait_for_start();
      peak_pulse::SpinBackoff spin;
      for (std::uint64_t i = 1; i <= kItems / 2; ++i)
        while (!mpmc.try_push(Item{i * 2 + static_cast<std::uint64_t>(p)})) spin.pause();
      finished.fetch_add(1);
    });
  }
  for (int c = 0; c < 2; ++c) {
    threads.emplace_back([&] {
      wait_for_start();
      peak_pulse::SpinBackoff spin;
      static std::atomic<std::uint64_t> taken{0};
      std::uint64_t sum = 0;
      while (taken.load(std::memory_order_relaxed) < kItems) {
        auto item = mpmc.try_pop();
        if (!item) {
          spin.pause();
          continue;
        }
        taken.fetch_add(1, std::memory_order_relaxed);
        sum += item->value;
      }
      mpmc_sum.fetch_add(sum);
      finished.fetch_add(1);
    });
  }

  armed.store(true, std::memory_order_seq_cst);
  phase.store(1, std::memory_order_release);
  // Wait for the work, not the threads: join may free thread state.
  while (finished.load() < 6) std::this_thread::yield();
  armed.store(false, std::memory_order_seq_cst);
  for (auto& t : threads) t.join();

  const std::uint64_t expect_spsc = kItems * (kItems + 1) / 2;
  std::uint64_t expect_mpmc = 0;
  for (std::uint64_t i = 1; i <= kItems / 2; ++i) expect_mpmc += i * 4 + 1;  // (2i) + (2i + 1)
  if (!ok.load() || spsc_sum.load() != expect_spsc || mpmc_sum.load() != expect_mpmc) {
    std::fputs("alloc_guard: wrong items delivered\n", stderr);
    return 1;
  }
  std::printf("alloc_guard: %llu SPSC and %llu MPMC items, 0 heap allocations while armed\n",
              static_cast<unsigned long long>(kItems), static_cast<unsigned long long>(kItems));
  return 0;
}
