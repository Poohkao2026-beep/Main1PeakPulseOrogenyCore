#pragma once
#include "peak_pulse/ring_buffer.hpp"

namespace peak_pulse {

// Exactly one producer and one consumer. Destruction requires both stopped.
template <NothrowMoveConstructible T, std::size_t Capacity>
class SpscRingBuffer final {
  static_assert(detail::valid_ring_buffer_capacity(Capacity));
  static_assert(Capacity <= static_cast<std::size_t>(-1) / 2);
 public:
  SpscRingBuffer() noexcept = default;
  SpscRingBuffer(const SpscRingBuffer&) = delete;
  SpscRingBuffer& operator=(const SpscRingBuffer&) = delete;

  template <typename... Args>
    requires std::is_nothrow_constructible_v<T, Args...>
  [[nodiscard]] bool try_emplace(Args&&... args) noexcept {
    const auto tail = tail_.load(std::memory_order_relaxed);
    if (tail - head_.load(std::memory_order_acquire) == Capacity) return false;
    slots_[tail & (Capacity - 1)].emplace(std::forward<Args>(args)...);
    tail_.store(tail + 1, std::memory_order_release);
    return true;
  }
  [[nodiscard]] bool try_push(T&& value) noexcept {
    return try_emplace(std::move(value));
  }
  [[nodiscard]] bool try_push(const T& value) noexcept
    requires std::is_nothrow_copy_constructible_v<T>
  {
    return try_emplace(value);
  }
  [[nodiscard]] std::optional<T> try_pop() noexcept {
    const auto head = head_.load(std::memory_order_relaxed);
    if (head == tail_.load(std::memory_order_acquire)) return std::nullopt;
    auto& slot = slots_[head & (Capacity - 1)];
    std::optional<T> result(std::in_place, std::move(*slot));
    slot.reset();
    head_.store(head + 1, std::memory_order_release);
    return result;
  }
  [[nodiscard]] static constexpr std::size_t capacity() noexcept { return Capacity; }
 private:
  alignas(cache_line_size) std::atomic<std::size_t> head_{0};
  alignas(cache_line_size) std::atomic<std::size_t> tail_{0};
  alignas(cache_line_size) std::array<std::optional<T>, Capacity> slots_{};
};

}
