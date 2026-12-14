// Model-checking harness for SpscRingBuffer, run by tools/model_check.py
// under GenMC (https://github.com/MPI-SWS/genmc). GenMC explores every
// execution the chosen memory model allows, not a sample of them: a pass is a
// proof for this harness's bounds (CAPACITY, ITEMS), not for every size.
#include <peak_pulse/spsc_ring_buffer.hpp>
#include <pthread.h>
#include <cassert>
#include <cstdint>

#ifndef CAPACITY
#define CAPACITY 1
#endif
#ifndef ITEMS
#define ITEMS 3
#endif

// One word per payload so GenMC sees plain loads and stores, not memcpy.
// The high half is the complement of the low half, so a torn or stale read
// fails the check.
using Word = std::uint64_t;
static Word encode(std::uint32_t i) { return (Word{~i} << 32) | i; }
static peak_pulse::SpscRingBuffer<Word, CAPACITY> queue;

static void* producer(void*) {
  for (std::uint32_t i = 1; i <= ITEMS; ++i) {
    while (!queue.try_push(encode(i))) {}
  }
  return nullptr;
}

static void* consumer(void*) {
  Word out = 0;
  for (std::uint32_t i = 1; i <= ITEMS; ++i) {
    while (!queue.try_pop(out)) {}
    assert(out == encode(i));
  }
  assert(!queue.try_pop(out));
  return nullptr;
}

int main() {
  pthread_t p, c;
  pthread_create(&p, nullptr, producer, nullptr);
  pthread_create(&c, nullptr, consumer, nullptr);
  pthread_join(p, nullptr);
  pthread_join(c, nullptr);
  return 0;
}
