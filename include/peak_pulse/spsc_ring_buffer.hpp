#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <limits>
#include <optional>
#include <type_traits>

namespace peak_pulse {

template <class T>
concept SpscPayload = std::is_object_v<T> && !std::is_array_v<T> &&
                      !std::is_const_v<T> && !std::is_volatile_v<T> &&
                      std::is_trivially_copyable_v<T> &&
                      std::is_trivially_copy_constructible_v<T> &&
                      std::is_trivially_copy_assignable_v<T>;

template <SpscPayload T, std::size_t Capacity>
  requires (Capacity > 0 && Capacity < std::numeric_limits<std::size_t>::max())
class SpscRingBuffer {
  static_assert(std::atomic<std::size_t>::is_always_lock_free,
                "SpscRingBuffer requires always-lock-free size_t atomics");
  static constexpr auto slot_count = Capacity + 1;

 public:
  static constexpr auto capacity = Capacity;
  static constexpr bool is_always_lock_free = true;

  SpscRingBuffer() noexcept = default;
  SpscRingBuffer(const SpscRingBuffer&) = delete;
  SpscRingBuffer& operator=(const SpscRingBuffer&) = delete;

  // Exactly one producer may call try_push.
  [[nodiscard]] bool try_push(const T& value) noexcept {
    const auto write = write_.load(std::memory_order_relaxed);
    const auto next = advance(write);
    if (next == read_.load(std::memory_order_acquire)) return false;
    slots_[write].emplace(value);
    write_.store(next, std::memory_order_release);
    return true;
  }

  // Exactly one consumer may call try_pop. Failure leaves value unchanged.
  [[nodiscard]] bool try_pop(T& value) noexcept {
    const auto read = read_.load(std::memory_order_relaxed);
    if (read == write_.load(std::memory_order_acquire)) return false;
    value = static_cast<const T&>(*slots_[read]);
    read_.store(advance(read), std::memory_order_release);
    return true;
  }

 private:
  static constexpr std::size_t advance(std::size_t pos) noexcept {
    return ++pos == slot_count ? 0 : pos;
  }

  alignas(64) std::atomic<std::size_t> write_{0};
  alignas(64) std::atomic<std::size_t> read_{0};
  std::array<std::optional<T>, slot_count> slots_{};
};

}  // namespace peak_pulse
