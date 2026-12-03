#include <peak_pulse/ring_buffer.hpp>
#include <peak_pulse/spsc_ring_buffer.hpp>

#include <cstdlib>

int main() {
  peak_pulse::MpmcRingBuffer<int, 2> queue;
  if (!queue.try_push(3) || !queue.try_push(7) || queue.try_push(12)) return EXIT_FAILURE;
  if (queue.try_pop() != 3 || !queue.try_push(12)) return EXIT_FAILURE;
  if (queue.try_pop() != 7 || queue.try_pop() != 12 || queue.try_pop()) return EXIT_FAILURE;
  peak_pulse::SpscRingBuffer<int, 1> channel;
  int received = 0;
  if (!channel.try_push(42) || channel.try_push(53) ||
      !channel.try_pop(received) || received != 42 || channel.try_pop(received)) return EXIT_FAILURE;
  return EXIT_SUCCESS;
}
