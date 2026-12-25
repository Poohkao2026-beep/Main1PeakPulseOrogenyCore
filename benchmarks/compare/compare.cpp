// Compares peak_pulse::SpscRingBuffer with rigtorp::SPSCQueue and
// moodycamel::ReaderWriterQueue on one producer and one consumer.
//
// Two measurements, both on 8-byte items:
//   throughput  One thread pushes 0, 1, 2, ... and the other pops and checks
//               each value arrives in order. Reported as million items/s.
//   round trip  Two queues. Thread A pushes a value and waits for thread B to
//               send it back on the second queue. Reported as mean ns per
//               round trip, which includes two hand-offs.
//
// Each run measures every queue once, in an order that rotates between runs,
// so slow drift on a shared machine spreads over all queues. Every run is
// validated; a wrong value or an item left behind aborts the program.

#include <peak_pulse/spsc_ring_buffer.hpp>

#include <readerwriterqueue.h>
#include <rigtorp/SPSCQueue.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#if defined(__linux__)
#include <pthread.h>
#include <sched.h>
#endif

namespace {

using Clock = std::chrono::steady_clock;
using Item = std::uint64_t;
constexpr std::size_t capacity = 1024;

// --- Adapters: one interface, the fastest non-allocating calls of each queue.

class PeakPulse {
  peak_pulse::SpscRingBuffer<Item, capacity> queue_;

 public:
  static constexpr std::string_view name = "peak_pulse::SpscRingBuffer";
  bool try_push(Item v) noexcept { return queue_.try_push(v); }
  bool try_pop(Item& v) noexcept { return queue_.try_pop(v); }
};

class Rigtorp {
  rigtorp::SPSCQueue<Item> queue_{capacity};

 public:
  static constexpr std::string_view name = "rigtorp::SPSCQueue";
  bool try_push(Item v) noexcept { return queue_.try_push(v); }
  bool try_pop(Item& v) noexcept {
    const Item* front = queue_.front();
    if (front == nullptr) return false;
    v = *front;
    queue_.pop();
    return true;
  }
};

class Moodycamel {
  // try_enqueue never allocates; the constructor preallocates room for at
  // least `capacity` items, and possibly more because of block rounding.
  moodycamel::ReaderWriterQueue<Item> queue_{capacity};

 public:
  static constexpr std::string_view name = "moodycamel::ReaderWriterQueue";
  bool try_push(Item v) noexcept { return queue_.try_enqueue(v); }
  bool try_pop(Item& v) noexcept { return queue_.try_dequeue(v); }
};

// --- Options

struct Options {
  int runs = 15;
  Item items = 20'000'000;
  Item round_trips = 1'000'000;
  std::optional<std::array<int, 2>> cpus;
  std::string json_path;
  bool allow_unoptimised = false;
};

[[noreturn]] void usage(const char* why) {
  std::cerr << "error: " << why << "\n"
            << "usage: peak_pulse_compare [--runs N] [--items N] [--round-trips N]\n"
            << "                          [--cpus A,B] [--json PATH] [--allow-unoptimised]\n";
  std::exit(2);
}

Options parse(int argc, char** argv) {
  Options o;
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg = argv[i];
    auto value = [&]() -> std::string {
      if (i + 1 >= argc) usage("missing value");
      return argv[++i];
    };
    if (arg == "--runs") {
      o.runs = std::stoi(value());
    } else if (arg == "--items") {
      o.items = std::stoull(value());
    } else if (arg == "--round-trips") {
      o.round_trips = std::stoull(value());
    } else if (arg == "--cpus") {
      const auto v = value();
      const auto comma = v.find(',');
      if (comma == std::string::npos) usage("--cpus takes two CPU numbers, as 1,2");
      o.cpus = std::array<int, 2>{std::stoi(v.substr(0, comma)), std::stoi(v.substr(comma + 1))};
    } else if (arg == "--json") {
      o.json_path = value();
    } else if (arg == "--allow-unoptimised") {
      o.allow_unoptimised = true;
    } else {
      usage("unknown option");
    }
  }
  if (o.runs < 1 || o.items < 1 || o.round_trips < 1) usage("counts must be positive");
#if !defined(__linux__)
  if (o.cpus) usage("--cpus is only supported on Linux");
#endif
  return o;
}

// --- Build facts, so a result can never hide how it was made.

constexpr bool optimised_build() {
#if defined(NDEBUG) && (defined(__OPTIMIZE__) || (defined(_MSC_VER) && !defined(_DEBUG)))
  return true;
#else
  return false;
#endif
}

constexpr bool sanitized_build() {
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
  return true;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || \
    __has_feature(undefined_behavior_sanitizer)
  return true;
#else
  return false;
#endif
#else
  return false;
#endif
}

std::string compiler() {
#if defined(__clang__)
  return "clang " __clang_version__;
#elif defined(__GNUC__)
  return "gcc " __VERSION__;
#elif defined(_MSC_VER)
  return "msvc " + std::to_string(_MSC_FULL_VER);
#else
  return "unknown";
#endif
}

void pin(std::optional<int> cpu) {
#if defined(__linux__)
  if (!cpu) return;
  cpu_set_t set;
  CPU_ZERO(&set);
  CPU_SET(*cpu, &set);
  if (pthread_setaffinity_np(pthread_self(), sizeof(set), &set) != 0) {
    std::cerr << "error: could not pin a thread to CPU " << *cpu << "\n";
    std::exit(1);
  }
#else
  (void)cpu;
#endif
}

std::optional<int> cpu_at(const Options& o, std::size_t index) {
  if (!o.cpus) return std::nullopt;
  return (*o.cpus)[index];
}

[[noreturn]] void invalid(std::string_view queue, std::string_view what) {
  std::cerr << "error: " << queue << " failed validation: " << what << "\n";
  std::exit(1);
}

// --- Measurements

template <class Queue>
double throughput(const Options& o) {
  auto queue = std::make_unique<Queue>();
  std::atomic<bool> go{false};
  std::thread producer([&] {
    pin(cpu_at(o, 0));
    while (!go.load(std::memory_order_acquire)) {
    }
    for (Item i = 0; i < o.items; ++i) {
      while (!queue->try_push(i)) {
      }
    }
  });
  pin(cpu_at(o, 1));
  Item value = 0;
  bool ordered = true;
  const auto start = Clock::now();
  go.store(true, std::memory_order_release);
  for (Item i = 0; i < o.items; ++i) {
    while (!queue->try_pop(value)) {
    }
    ordered = ordered && value == i;
  }
  const auto stop = Clock::now();
  producer.join();
  if (!ordered) invalid(Queue::name, "items arrived out of order or changed");
  if (queue->try_pop(value)) invalid(Queue::name, "an item was left in the queue");
  const std::chrono::duration<double> seconds = stop - start;
  return static_cast<double>(o.items) / seconds.count() / 1e6;
}

template <class Queue>
double round_trip(const Options& o) {
  auto there = std::make_unique<Queue>();
  auto back = std::make_unique<Queue>();
  std::atomic<bool> go{false};
  std::thread echo([&] {
    pin(cpu_at(o, 1));
    while (!go.load(std::memory_order_acquire)) {
    }
    Item value = 0;
    for (Item i = 0; i < o.round_trips; ++i) {
      while (!there->try_pop(value)) {
      }
      while (!back->try_push(value)) {
      }
    }
  });
  pin(cpu_at(o, 0));
  Item value = 0;
  bool echoed = true;
  const auto start = Clock::now();
  go.store(true, std::memory_order_release);
  for (Item i = 0; i < o.round_trips; ++i) {
    while (!there->try_push(i)) {
    }
    while (!back->try_pop(value)) {
    }
    echoed = echoed && value == i;
  }
  const auto stop = Clock::now();
  echo.join();
  if (!echoed) invalid(Queue::name, "a round trip returned the wrong value");
  const std::chrono::duration<double, std::nano> ns = stop - start;
  return ns.count() / static_cast<double>(o.round_trips);
}

struct Series {
  std::string_view name;
  std::function<double(const Options&)> throughput;
  std::function<double(const Options&)> round_trip;
  std::vector<double> mitems_per_s;
  std::vector<double> rtt_ns;
};

template <class Queue>
Series series() {
  return {Queue::name, throughput<Queue>, round_trip<Queue>, {}, {}};
}

double median(std::vector<double> v) {
  std::sort(v.begin(), v.end());
  const auto n = v.size();
  return n % 2 == 1 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2.0;
}

void json_array(std::ostream& out, const std::vector<double>& v) {
  out << '[';
  for (std::size_t i = 0; i < v.size(); ++i) out << (i ? "," : "") << v[i];
  out << ']';
}

void write_json(const Options& o, const std::vector<Series>& all) {
  std::ofstream out(o.json_path);
  if (!out) {
    std::cerr << "error: cannot write " << o.json_path << "\n";
    std::exit(1);
  }
  out << std::setprecision(6);
  out << "{\n  \"schema\": \"peak_pulse_compare/1\",\n"
      << "  \"build\": {\"compiler\": \"" << compiler() << "\", \"config\": \""
      << PEAK_PULSE_COMPARE_BUILD_TYPE << "\", \"optimised\": "
      << (optimised_build() ? "true" : "false")
      << ", \"sanitized\": " << (sanitized_build() ? "true" : "false") << "},\n"
      << "  \"setup\": {\"item_bytes\": " << sizeof(Item) << ", \"capacity\": " << capacity
      << ", \"runs\": " << o.runs << ", \"items_per_run\": " << o.items
      << ", \"round_trips_per_run\": " << o.round_trips
      << ", \"hardware_threads\": " << std::thread::hardware_concurrency()
      << ", \"pinned_cpus\": ";
  if (o.cpus) {
    out << '[' << (*o.cpus)[0] << ',' << (*o.cpus)[1] << ']';
  } else {
    out << "null";
  }
  out << ", \"wait\": \"busy spin\"},\n  \"queues\": [\n";
  for (std::size_t q = 0; q < all.size(); ++q) {
    const auto& s = all[q];
    out << "    {\"name\": \"" << s.name << "\",\n"
        << "     \"throughput_mitems_per_s\": {\"median\": " << median(s.mitems_per_s)
        << ", \"min\": " << *std::min_element(s.mitems_per_s.begin(), s.mitems_per_s.end())
        << ", \"max\": " << *std::max_element(s.mitems_per_s.begin(), s.mitems_per_s.end())
        << ", \"runs\": ";
    json_array(out, s.mitems_per_s);
    out << "},\n     \"round_trip_ns\": {\"median\": " << median(s.rtt_ns)
        << ", \"min\": " << *std::min_element(s.rtt_ns.begin(), s.rtt_ns.end())
        << ", \"max\": " << *std::max_element(s.rtt_ns.begin(), s.rtt_ns.end())
        << ", \"runs\": ";
    json_array(out, s.rtt_ns);
    out << "}}" << (q + 1 < all.size() ? "," : "") << "\n";
  }
  out << "  ]\n}\n";
}

}  // namespace

int main(int argc, char** argv) {
  const Options o = parse(argc, argv);
  if ((!optimised_build() || sanitized_build()) && !o.allow_unoptimised) {
    std::cerr << "error: build with optimisation, NDEBUG and no sanitizer to measure.\n"
              << "       Pass --allow-unoptimised only to check that the program runs.\n";
    return 2;
  }

  std::vector<Series> all{series<PeakPulse>(), series<Rigtorp>(), series<Moodycamel>()};

  // One short untimed pass of each, so first-touch page faults and frequency
  // ramp-up land outside the measured runs.
  Options warm = o;
  warm.items = std::min<Item>(o.items, 1'000'000);
  warm.round_trips = std::min<Item>(o.round_trips, 100'000);
  for (auto& s : all) {
    (void)s.throughput(warm);
    (void)s.round_trip(warm);
  }

  for (int run = 0; run < o.runs; ++run) {
    for (std::size_t k = 0; k < all.size(); ++k) {
      auto& s = all[(static_cast<std::size_t>(run) + k) % all.size()];
      s.mitems_per_s.push_back(s.throughput(o));
      s.rtt_ns.push_back(s.round_trip(o));
    }
    std::cerr << "run " << (run + 1) << "/" << o.runs << " done\n";
  }

  std::cout << std::fixed << std::setprecision(1);
  std::cout << "queue                            throughput Mitems/s (median, min-max)"
               "   round trip ns (median, min-max)\n";
  for (const auto& s : all) {
    std::cout << std::left << std::setw(33) << s.name << std::right << std::setw(8)
              << median(s.mitems_per_s) << "  ("
              << *std::min_element(s.mitems_per_s.begin(), s.mitems_per_s.end()) << "-"
              << *std::max_element(s.mitems_per_s.begin(), s.mitems_per_s.end()) << ")"
              << std::setw(20) << median(s.rtt_ns) << "  ("
              << *std::min_element(s.rtt_ns.begin(), s.rtt_ns.end()) << "-"
              << *std::max_element(s.rtt_ns.begin(), s.rtt_ns.end()) << ")\n";
  }
  if (!o.json_path.empty()) write_json(o, all);
  return EXIT_SUCCESS;
}
