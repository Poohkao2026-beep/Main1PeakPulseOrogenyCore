#include "peak_pulse/spsc_ring_buffer.hpp"
#include <gtest/gtest.h>
#include <latch>
#include <thread>
#include <chrono>

namespace peak_pulse {
namespace {
struct StalledValue {
  int value;
  StalledValue(int v, std::latch* entered = nullptr,
               std::latch* release = nullptr) noexcept : value(v) {
    if (entered) {
      entered->count_down();
      release->wait();
    }
  }
};

TEST(QueueContract, UnpublishedHeadCanHidePublishedSuccessor) {
  MpmcRingBuffer<StalledValue, 4> queue;
  std::latch entered(1), release(1);
  bool inserted = false;
  std::thread producer([&] { inserted = queue.try_emplace(1, &entered, &release); });
  entered.wait();
  const bool second = queue.try_emplace(2);
  const bool head_unavailable = !queue.try_pop().has_value();
  release.count_down();
  producer.join();
  EXPECT_TRUE(inserted);
  EXPECT_TRUE(second);
  EXPECT_TRUE(head_unavailable);
  const auto first = queue.try_pop();
  const auto next = queue.try_pop();
  ASSERT_TRUE(first.has_value());
  ASSERT_TRUE(next.has_value());
  EXPECT_EQ(first->value, 1);
  EXPECT_EQ(next->value, 2);
}

TEST(QueueContract, CompactSlotsPreserveFifo) {
  MpmcRingBuffer<int, 4, false> queue;
  for (int i = 0; i < 1000; ++i) {
    ASSERT_TRUE(queue.try_emplace(i));
    ASSERT_EQ(queue.try_pop(), i);
  }
}

TEST(QueueContract, SpscFullEmptyAndWrap) {
  SpscRingBuffer<int, 2> queue;
  EXPECT_FALSE(queue.try_pop());
  for (int i = 0; i < 1000; ++i) {
    ASSERT_TRUE(queue.try_emplace(i));
    ASSERT_TRUE(queue.try_emplace(i + 1));
    EXPECT_FALSE(queue.try_emplace(-1));
    ASSERT_EQ(queue.try_pop(), i);
    ASSERT_EQ(queue.try_pop(), i + 1);
    EXPECT_FALSE(queue.try_pop());
  }
}

TEST(QueueContract, SpscConcurrentFifo) {
  SpscRingBuffer<int, 64> queue;
  constexpr int count = 100000;
  std::atomic<bool> stop{false};
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
  std::thread producer([&] {
    for (int i = 0; i < count; ++i) {
      while (!queue.try_emplace(i)) {
        if (stop.load(std::memory_order_relaxed)) return;
        std::this_thread::yield();
      }
    }
  });
  int received = 0;
  bool ordered = true;
  while (received < count && std::chrono::steady_clock::now() < deadline) {
    if (auto value = queue.try_pop()) {
      ordered = ordered && *value == received;
      ++received;
    } else std::this_thread::yield();
  }
  stop.store(true, std::memory_order_relaxed);
  producer.join();
  EXPECT_EQ(received, count);
  EXPECT_TRUE(ordered);
}
}
}
