#include <peak_pulse/ring_buffer.hpp>
#include <peak_pulse/spsc_ring_buffer.hpp>

#include <cstdlib>

int main() {
  // MPMC: FIFO order, a rejected push when full, and reuse of a freed slot.
  peak_pulse::MpmcRingBuffer<int, 2> queue;
  if (queue.try_pop() || !queue.try_push(41) || !queue.try_push(42) || queue.try_push(43)) {
    return EXIT_FAILURE;
  }
  if (queue.try_pop() != 41 || !queue.try_push(43)) {
    return EXIT_FAILURE;
  }
  if (queue.try_pop() != 42 || queue.try_pop() != 43 || queue.try_pop()) {
    return EXIT_FAILURE;
  }

  // SPSC: a one-item channel rejects a second push until the first is popped.
  peak_pulse::SpscRingBuffer<int, 1> channel;
  int received = 0;
  if (!channel.try_push(42) || channel.try_push(53) || !channel.try_pop(received) ||
      received != 42 || channel.try_pop(received)) {
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
