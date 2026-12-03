#include <peak_pulse/ring_buffer.hpp>

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <semaphore>
#include <thread>
#include <utility>

namespace {
using namespace std::chrono_literals;

struct Gate {
  std::binary_semaphore claimed{0};
  std::binary_semaphore resume{0};
};
thread_local Gate* pause_on_next_move = nullptr;

struct Item {
  int value;
  explicit Item(int v) noexcept : value(v) {}
  Item(Item&& other) noexcept : value(other.value) {
    if (auto* gate = std::exchange(pause_on_next_move, nullptr)) {
      gate->claimed.release();
      gate->resume.acquire();
    }
  }
};

using Queue = peak_pulse::MpmcRingBuffer<Item, 2>;

bool has(const std::optional<Item>& item, int value) {
  return item.has_value() && item->value == value;
}

bool producer_pause() {
  Queue queue;
  Gate gate;
  bool first_pushed = false;
  std::thread producer([&] {
    pause_on_next_move = &gate;
    first_pushed = queue.try_push(Item{10});
  });
  if (!gate.claimed.try_acquire_for(5s)) {
    std::cerr << "Producer never reached construction after reservation\n";
    std::abort();
  }

  const bool second_pushed = queue.try_push(Item{20});
  const bool pop_reported_unavailable = !queue.try_pop();
  const bool third_push_reported_unavailable = !queue.try_push(Item{30});
  gate.resume.release();
  producer.join();

  const auto first = queue.try_pop();
  const auto second = queue.try_pop();
  const bool recovered = queue.try_push(Item{30}) && has(queue.try_pop(), 30);

  if (first_pushed && second_pushed && pop_reported_unavailable &&
      third_push_reported_unavailable && has(first, 10) && has(second, 20) && recovered) {
    std::cout << "PASS producer gap: later push completes, head pop is unavailable, "
                 "queue stalls after filling and recovers in order\n";
    return true;
  }
  std::cerr << "Producer-gap behavior changed; review the progress contract\n";
  return false;
}

bool consumer_pause() {
  Queue queue;
  if (!queue.try_push(Item{10}) || !queue.try_push(Item{20})) {
    std::cerr << "Could not fill the capacity-two queue\n";
    return false;
  }
  Gate gate;
  int first_value = -1;
  std::thread consumer([&] {
    pause_on_next_move = &gate;
    if (const auto first = queue.try_pop()) first_value = first->value;
  });
  if (!gate.claimed.try_acquire_for(5s)) {
    std::cerr << "Consumer never reached extraction after reservation\n";
    std::abort();
  }

  const auto second = queue.try_pop();
  const bool push_reported_unavailable = !queue.try_push(Item{30});
  gate.resume.release();
  consumer.join();

  const bool recovered = queue.try_push(Item{30}) && has(queue.try_pop(), 30);
  if (first_value == 10 && has(second, 20) && push_reported_unavailable && recovered) {
    std::cout << "PASS consumer gap: later pop completes, producers cannot reuse "
                 "the first slot until extraction finishes\n";
    return true;
  }
  std::cerr << "Consumer-gap behavior changed; review the progress contract\n";
  return false;
}
}

int main() {
  const Queue queue;
  std::cout << "Atomic operations lock-free on this host: "
            << std::boolalpha << queue.atomic_operations_are_lock_free() << '\n';
  const bool producer_passed = producer_pause();
  const bool consumer_passed = consumer_pause();
  return producer_passed && consumer_passed ? EXIT_SUCCESS : EXIT_FAILURE;
}
