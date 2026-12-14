// The queues' hot paths as plain functions, so tools/codegen_check.py can read
// their assembly. Each function is one call; nothing here runs.
#include <peak_pulse/ring_buffer.hpp>
#include <peak_pulse/spsc_ring_buffer.hpp>

#include <cstdint>
#include <utility>

using Spsc = peak_pulse::SpscRingBuffer<std::uint64_t, 1024>;
using Mpmc = peak_pulse::MpmcRingBuffer<std::uint64_t, 1024>;

extern "C" bool pp_spsc_push(Spsc& queue, const std::uint64_t& value) noexcept {
  return queue.try_push(value);
}

extern "C" bool pp_spsc_pop(Spsc& queue, std::uint64_t& value) noexcept {
  return queue.try_pop(value);
}

extern "C" bool pp_mpmc_push(Mpmc& queue, std::uint64_t value) noexcept {
  return queue.try_push(std::move(value));
}

extern "C" bool pp_mpmc_pop(Mpmc& queue, std::uint64_t& value) noexcept {
  auto item = queue.try_pop();
  if (item) value = *item;
  return item.has_value();
}

extern "C" void pp_spin_pause() noexcept {
  peak_pulse::SpinBackoff spin;
  spin.pause();
}
