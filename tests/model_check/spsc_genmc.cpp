// Model-checking harness for SpscRingBuffer, run by tools/model_check.py
// under GenMC (https://github.com/MPI-SWS/genmc). GenMC explores every
// execution the chosen memory model allows, not a sample of them: a pass is a
// proof for this harness's bounds (CAPACITY, ITEMS), not for every size.
#include <peak_pulse/spsc_ring_buffer.hpp>
#include <genmc.h>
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

// Each push or pop is attempted once, and GenMC drops every execution in
// which that attempt fails (__VERIFIER_assume). The usual retry loop is not
// needed and would not terminate: a failed call refreshes the cached peer
// index, which is a store, so GenMC cannot bound the loop as a spin loop.
// Dropping failed attempts loses no behaviour. A failed call touches no slot
// and leaves its cache equal to its own position, so a retry always reloads
// the peer index; any value that a retry could read, the single attempt can
// read too, and GenMC explores every such value.
#define ATTEMPT(call) __VERIFIER_assume(call)

static void* producer(void*) {
  for (std::uint32_t i = 1; i <= ITEMS; ++i) {
    ATTEMPT(queue.try_push(encode(i)));
  }
  return nullptr;
}

static void* consumer(void*) {
  Word out = 0;
  for (std::uint32_t i = 1; i <= ITEMS; ++i) {
    ATTEMPT(queue.try_pop(out));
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
