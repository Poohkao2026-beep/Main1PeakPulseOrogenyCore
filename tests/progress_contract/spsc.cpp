#include <peak_pulse/spsc_ring_buffer.hpp>

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <semaphore>
#include <thread>
#include <type_traits>

namespace {

using Id = std::uint64_t;
struct Event {
  Id seq;
  Id check;
  explicit Event(Id id) noexcept : seq(id), check(~id) {}
};

template <class T, std::size_t Capacity>
concept HasQueue = requires { typename peak_pulse::SpscRingBuffer<T, Capacity>; };

static_assert(HasQueue<Event, 1>);
static_assert(!HasQueue<Event, 0>);
static_assert(!HasQueue<const Event, 1>);
static_assert(!HasQueue<std::thread, 1>);
static_assert(!std::is_copy_constructible_v<peak_pulse::SpscRingBuffer<Event, 1>>);
static_assert(peak_pulse::SpscRingBuffer<Event, 1>::is_always_lock_free);
#if defined(PEAK_PULSE_SPSC_CACHE_LINE_SIZE)
#elif defined(__APPLE__) && (defined(__aarch64__) || defined(__arm64__))
static_assert(peak_pulse::spsc_cache_line_size == 128, "Apple Silicon lines are 128 bytes");
#else
static_assert(peak_pulse::spsc_cache_line_size == 64);
#endif
// The producer and consumer indices each start a new line.
static_assert(alignof(peak_pulse::SpscRingBuffer<Event, 1>) ==
              peak_pulse::spsc_cache_line_size);
static_assert(sizeof(peak_pulse::SpscRingBuffer<Event, 1>) >=
              2 * peak_pulse::spsc_cache_line_size);

bool capacity_and_wrap() {
  peak_pulse::SpscRingBuffer<Event, 1> one;
  Event out{99};
  for (Id i = 0; i < 100'000; ++i) {
    if (!one.try_push(Event{i}) || one.try_push(Event{99})) return false;
    if (!one.try_pop(out) || out.seq != i || out.check != ~i) return false;
    if (one.try_pop(out) || out.seq != i || out.check != ~i) return false;
  }
  return true;
}

bool paused_peers() {
  peak_pulse::SpscRingBuffer<Event, 3> queue;
  std::binary_semaphore drain{0}, drained{0};
  bool ok = false;
  std::jthread consumer([&] {
    drain.acquire();
    Event out{99};
    const bool first = queue.try_pop(out) && out.seq == 1 && out.check == ~Id{1};
    const bool second = queue.try_pop(out) && out.seq == 2 && out.check == ~Id{2};
    const bool third = queue.try_pop(out) && out.seq == 3 && out.check == ~Id{3};
    ok = first && second && third && !queue.try_pop(out) && out.seq == 3;
    drained.release();
  });
  // No consumer work while the queue fills, then no producer work while it drains.
  const bool filled = queue.try_push(Event{1}) && queue.try_push(Event{2}) &&
                      queue.try_push(Event{3}) && !queue.try_push(Event{4});
  drain.release();
  drained.acquire();
  consumer.join();
  Event out{99};
  return filled && ok && queue.try_push(Event{4}) && queue.try_pop(out) && out.seq == 4;
}

template <std::size_t Capacity>
bool threaded(Id count) {
  // On the heap, not the stack: Clang's ThreadSanitizer leaves out accesses to
  // a local it judges not to escape, and with the queue inlined into this
  // function it did so for the slot reads. The weakened-publication mutant
  // then went unseen in every Clang 18 run at -O1, while GCC caught it.
  auto owned = std::make_unique<peak_pulse::SpscRingBuffer<Event, Capacity>>();
  auto& queue = *owned;
  std::jthread producer([&] {
    for (Id i = 0; i < count; ++i) {
      while (!queue.try_push(Event{i})) std::this_thread::yield();
    }
  });
  Event out{0};
  bool ok = true;
  for (Id i = 0; i < count; ++i) {
    while (!queue.try_pop(out)) std::this_thread::yield();
    ok = (out.seq == i && out.check == ~i) && ok;
  }
  producer.join();
  return ok && !queue.try_pop(out);
}

}  // namespace

int main() {
  if (!capacity_and_wrap()) { std::cerr << "capacity or wrap failed\n"; return EXIT_FAILURE; }
  if (!paused_peers()) { std::cerr << "peer progress failed\n"; return EXIT_FAILURE; }
  if (!threaded<1>(50'000) || !threaded<31>(1'000'000) || !threaded<1024>(1'000'000)) {
    std::cerr << "concurrent FIFO or payload integrity failed\n"; return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
