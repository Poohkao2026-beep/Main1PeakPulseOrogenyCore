// peak_pulse_latency: one-way queue latency without coordinated omission.
//
// A producer offers items on a fixed schedule: item i is due at t0 + i/rate.
// Each item carries its due time, and the consumer records
//
//   response = receive time - due time      (what a caller of the queue waits)
//   service  = receive time - actual push   (what most benchmarks report)
//
// If the producer falls behind (preempted, or the queue was full), its later
// items are still measured from when they were due, so the stall shows up in
// the response histogram instead of being skipped. The gap between the two
// histograms is the coordinated omission a send-time stamp would hide.
//
// Jitter controls, each reported in the JSON so a run says what it had:
//   --cpus A,B   pin producer and consumer (pthread_setaffinity_np)
//   --mlock      mlockall(MCL_CURRENT | MCL_FUTURE) after pre-faulting
//   --wait       spin (pause instruction) or yield (sched_yield)
//   --timer      tsc (lfence; rdtsc; lfence or isb; cntvct_el0, calibrated)
//                or steady (steady_clock)
// --rate 0 drops the schedule and every timer read: the producer pushes back
// to back and the run reports throughput only.
// --queue none runs no queue: one pinned thread reads the timer in a loop and
// records every gap, which measures how often the machine itself stalls.
//
// The queue, both histograms and the item buffer are allocated and touched
// before the run, and a global operator new counts any allocation while the
// threads run; --alloc-guard abort turns one into an immediate abort.
//
// Every result records how the binary was built (optimised, NDEBUG,
// sanitizers, compiler). tools/latency_gate.py refuses a run from a debug or
// sanitized build, so such numbers cannot reach a before/after table.
#include <peak_pulse/ring_buffer.hpp>
#include <peak_pulse/spsc_ring_buffer.hpp>

#include "histogram.hpp"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <new>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#if defined(__linux__)
#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/utsname.h>
#include <cerrno>
#endif
#if defined(__APPLE__)
#include <sys/sysctl.h>
#endif
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__)
#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <x86intrin.h>
#endif
#define PP_X86 1
#endif

// What this binary was built with, recorded in every result so that
// tools/latency_gate.py can refuse numbers from a debug or sanitized build.
#if defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define PP_TSAN 1
#endif
#if __has_feature(address_sanitizer)
#define PP_ASAN 1
#endif
#endif
#if defined(__SANITIZE_THREAD__)
#define PP_TSAN 1
#endif
#if defined(__SANITIZE_ADDRESS__)
#define PP_ASAN 1
#endif
#if defined(__OPTIMIZE__)
constexpr bool kOptimized = true;
#elif defined(_MSC_VER) && !defined(_DEBUG)
constexpr bool kOptimized = true;  // MSVC names no optimisation macro; _DEBUG marks Debug
#else
constexpr bool kOptimized = false;
#endif
#if defined(NDEBUG)
constexpr bool kNdebug = true;
#else
constexpr bool kNdebug = false;
#endif
#if defined(PP_TSAN) && defined(PP_ASAN)
constexpr const char* kSanitizers = "address,thread";
#elif defined(PP_TSAN)
constexpr const char* kSanitizers = "thread";
#elif defined(PP_ASAN)
constexpr const char* kSanitizers = "address";
#else
constexpr const char* kSanitizers = "";
#endif
#if defined(__VERSION__)
constexpr const char* kCompiler = __VERSION__;
#elif defined(_MSC_FULL_VER)
#define PP_STR2(x) #x
#define PP_STR(x) PP_STR2(x)
constexpr const char* kCompiler = "MSVC " PP_STR(_MSC_FULL_VER);
#else
constexpr const char* kCompiler = "unknown";
#endif
#if defined(PP_COMPILER_ID)
constexpr const char* kCompilerId = PP_COMPILER_ID;
#else
constexpr const char* kCompilerId = "";
#endif
#if defined(PP_CXX_FLAGS)
constexpr const char* kCxxFlags = PP_CXX_FLAGS;
#else
constexpr const char* kCxxFlags = "";
#endif

// ---------------------------------------------------------------- allocation guard
namespace {
std::atomic<bool> g_alloc_armed{false};
std::atomic<bool> g_alloc_abort{false};
std::atomic<std::uint64_t> g_alloc_count{0};

void* counted_alloc(std::size_t size) {
  if (g_alloc_armed.load(std::memory_order_relaxed)) {
    g_alloc_count.fetch_add(1, std::memory_order_relaxed);
    if (g_alloc_abort.load(std::memory_order_relaxed)) {
      static const char msg[] = "peak_pulse_latency: heap allocation on the hot path\n";
      std::fwrite(msg, 1, sizeof msg - 1, stderr);
      std::abort();
    }
  }
  if (void* p = std::malloc(size == 0 ? 1 : size)) return p;
  throw std::bad_alloc();
}
}  // namespace

void* operator new(std::size_t size) { return counted_alloc(size); }
void* operator new[](std::size_t size) { return counted_alloc(size); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace {

using peak_pulse::bench::LatencyHistogram;
using SteadyClock = std::chrono::steady_clock;

// ---------------------------------------------------------------- timers
enum class TimerKind { steady, tsc };

inline std::uint64_t steady_ns() noexcept {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(
          SteadyClock::now().time_since_epoch())
          .count());
}

// Serialized on both sides, as the ARM64 read is with isb: the fences stop
// the CPU from moving the read before earlier work or later work before it,
// so a timestamp brackets the push or pop it is meant to time.
inline std::uint64_t raw_ticks() noexcept {
#if defined(PP_X86)
  _mm_lfence();
  const std::uint64_t value = __rdtsc();
  _mm_lfence();
  return value;
#elif defined(__aarch64__)
  std::uint64_t value;
  asm volatile("isb; mrs %0, cntvct_el0" : "=r"(value) : : "memory");
  return value;
#else
  return steady_ns();
#endif
}

struct Timer {
  TimerKind kind = TimerKind::tsc;
  double ns_per_tick = 1.0;
  [[nodiscard]] std::uint64_t now() const noexcept {
    return kind == TimerKind::tsc ? raw_ticks() : steady_ns();
  }
  [[nodiscard]] std::uint64_t to_ns(std::uint64_t ticks) const noexcept {
    return kind == TimerKind::tsc
               ? static_cast<std::uint64_t>(static_cast<double>(ticks) * ns_per_tick)
               : ticks;
  }
  [[nodiscard]] std::uint64_t from_ns(double ns) const noexcept {
    return kind == TimerKind::tsc ? static_cast<std::uint64_t>(ns / ns_per_tick)
                                  : static_cast<std::uint64_t>(ns);
  }
};

double calibrate_ns_per_tick() {
  const auto s0 = steady_ns();
  const auto t0 = raw_ticks();
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  const auto s1 = steady_ns();
  const auto t1 = raw_ticks();
  return static_cast<double>(s1 - s0) / static_cast<double>(t1 - t0);
}

// Median cost of one timer read, from 101 batches of 1000 back-to-back reads.
template <class Read>
double read_cost_ns(Read read) {
  std::vector<double> batches;
  volatile std::uint64_t sink = 0;
  for (int b = 0; b < 101; ++b) {
    const auto s0 = steady_ns();
    for (int i = 0; i < 1000; ++i) sink = sink + read();
    batches.push_back(static_cast<double>(steady_ns() - s0) / 1000.0);
  }
  std::sort(batches.begin(), batches.end());
  return batches[batches.size() / 2];
}

// ---------------------------------------------------------------- waiting
enum class WaitKind { spin, yield };

inline void cpu_relax() noexcept {
#if defined(PP_X86)
  _mm_pause();
#elif defined(__aarch64__)
  asm volatile("yield" ::: "memory");
#else
  std::atomic_signal_fence(std::memory_order_seq_cst);
#endif
}

inline void wait_once(WaitKind kind) noexcept {
  if (kind == WaitKind::spin) {
    cpu_relax();
  } else {
    std::this_thread::yield();
  }
}

// ---------------------------------------------------------------- options
struct Options {
  std::string queue = "spsc";
  double rate = 1'000'000.0;
  double seconds = 5.0;
  double warmup_seconds = 1.0;
  WaitKind wait = WaitKind::spin;
  TimerKind timer = TimerKind::tsc;
  int producer_cpu = -1;
  int consumer_cpu = -1;
  bool mlock = false;
  bool alloc_abort = false;
  std::string json;
  std::string label;
};

[[noreturn]] void usage(const char* error) {
  if (error) std::fprintf(stderr, "error: %s\n\n", error);
  std::fprintf(stderr,
               "Usage: peak_pulse_latency [--queue spsc|mpmc|none] [--rate ITEMS_PER_S]\n"
               "  [--seconds S] [--warmup-seconds S] [--wait spin|yield]\n"
               "  [--timer tsc|steady] [--cpus PRODUCER,CONSUMER] [--mlock]\n"
               "  [--alloc-guard count|abort] [--label TEXT] [--json PATH]\n");
  std::exit(error ? 2 : 0);
}

Options parse(int argc, char** argv) {
  Options o;
  for (int i = 1; i < argc; ++i) {
    const std::string_view a(argv[i]);
    auto next = [&]() -> std::string {
      if (i + 1 >= argc) usage("missing value");
      return argv[++i];
    };
    if (a == "--queue") {
      o.queue = next();
      if (o.queue != "spsc" && o.queue != "mpmc" && o.queue != "none")
        usage("--queue must be spsc, mpmc or none");
    } else if (a == "--rate") {
      o.rate = std::stod(next());
    } else if (a == "--seconds") {
      o.seconds = std::stod(next());
    } else if (a == "--warmup-seconds") {
      o.warmup_seconds = std::stod(next());
    } else if (a == "--wait") {
      const auto v = next();
      if (v == "spin") o.wait = WaitKind::spin;
      else if (v == "yield") o.wait = WaitKind::yield;
      else usage("--wait must be spin or yield");
    } else if (a == "--timer") {
      const auto v = next();
      if (v == "tsc") o.timer = TimerKind::tsc;
      else if (v == "steady") o.timer = TimerKind::steady;
      else usage("--timer must be tsc or steady");
    } else if (a == "--cpus") {
      const auto v = next();
      // std::from_chars, not sscanf, which MSVC rejects as unsafe under /WX.
      const char* end = v.data() + v.size();
      const auto first = std::from_chars(v.data(), end, o.producer_cpu);
      if (first.ec != std::errc{} || first.ptr == end || *first.ptr != ',' ||
          std::from_chars(first.ptr + 1, end, o.consumer_cpu).ptr != end)
        usage("--cpus takes PRODUCER,CONSUMER");
    } else if (a == "--mlock") {
      o.mlock = true;
    } else if (a == "--alloc-guard") {
      const auto v = next();
      if (v == "abort") o.alloc_abort = true;
      else if (v != "count") usage("--alloc-guard must be count or abort");
    } else if (a == "--json") {
      o.json = next();
    } else if (a == "--label") {
      o.label = next();
    } else if (a == "--help" || a == "-h") {
      usage(nullptr);
    } else {
      usage("unknown option");
    }
  }
  if (o.rate < 0 || o.seconds <= 0 || o.warmup_seconds < 0) usage("rate and seconds must not be negative");
  return o;
}

// ---------------------------------------------------------------- environment
std::string read_first_line(const char* path) {
  std::ifstream in(path);
  std::string line;
  if (in) std::getline(in, line);
  return line;
}

std::string json_escape(const std::string& s) {
  std::string out;
  for (char c : s) {
    if (c == '"' || c == '\\') out += '\\';
    if (static_cast<unsigned char>(c) < 0x20) continue;
    out += c;
  }
  return out;
}

bool pin_to(int cpu) {
#if defined(__linux__)
  if (cpu < 0) return false;
  cpu_set_t set;
  CPU_ZERO(&set);
  CPU_SET(cpu, &set);
  return pthread_setaffinity_np(pthread_self(), sizeof set, &set) == 0;
#else
  (void)cpu;
  return false;
#endif
}

struct ThreadStats {
  long voluntary_switches = 0;
  long involuntary_switches = 0;
  long minor_faults = 0;
  long major_faults = 0;
};

ThreadStats thread_stats() {
  ThreadStats s;
#if defined(__linux__) && defined(RUSAGE_THREAD)
  rusage u{};
  if (getrusage(RUSAGE_THREAD, &u) == 0) {
    s.voluntary_switches = u.ru_nvcsw;
    s.involuntary_switches = u.ru_nivcsw;
    s.minor_faults = u.ru_minflt;
    s.major_faults = u.ru_majflt;
  }
#endif
  return s;
}

ThreadStats delta(const ThreadStats& a, const ThreadStats& b) {
  return {b.voluntary_switches - a.voluntary_switches,
          b.involuntary_switches - a.involuntary_switches,
          b.minor_faults - a.minor_faults, b.major_faults - a.major_faults};
}

// ---------------------------------------------------------------- the run
constexpr std::size_t kCapacity = 1024;  // slots in either queue

struct Item {
  std::uint64_t due = 0;   // timer ticks when the schedule wanted it sent
  std::uint64_t sent = 0;  // timer ticks when the producer actually pushed it
};

// The machine as the run saw it, so a result file names its own hardware
// instead of relying on a README written later. Fields a platform does not
// expose are left out rather than guessed.
std::string machine_json() {
  std::ostringstream m;
  m << "{";
  const char* sep = "";
  auto field = [&](const char* key, const std::string& value) {
    if (value.empty()) return;
    m << sep << "\"" << key << "\": \"" << json_escape(value) << "\"";
    sep = ", ";
  };
#if defined(__linux__)
  std::ifstream cpuinfo("/proc/cpuinfo");
  std::string line, model, microcode, flags;
  while (std::getline(cpuinfo, line)) {
    const auto colon = line.find(':');
    if (colon == std::string::npos) continue;
    std::string key = line.substr(0, colon);
    key.erase(key.find_last_not_of(" \t") + 1);
    const std::string value = colon + 2 <= line.size() ? line.substr(colon + 2) : "";
    if (model.empty() && (key == "model name" || key == "Model")) model = value;
    if (microcode.empty() && key == "microcode") microcode = value;
    if (flags.empty() && (key == "flags" || key == "Features")) flags = " " + value + " ";
    if (key == "processor" && value != "0") break;  // the first CPU is enough
  }
  field("cpu_model", model);
  field("microcode", microcode);
  field("hypervisor", flags.find(" hypervisor ") != std::string::npos ? "yes" : flags.empty() ? "" : "no");
  for (int index = 0; index < 8; ++index) {
    const std::string dir = "/sys/devices/system/cpu/cpu0/cache/index" + std::to_string(index) + "/";
    const std::string level = read_first_line((dir + "level").c_str());
    if (level.empty()) break;
    const std::string type = read_first_line((dir + "type").c_str());
    const std::string name = "l" + level + (type == "Data" ? "d" : type == "Instruction" ? "i" : "");
    field(name.c_str(), read_first_line((dir + "size").c_str()));
    if (type != "Instruction") {
      field((name + "_shared_with").c_str(), read_first_line((dir + "shared_cpu_list").c_str()));
    }
  }
  field("smt_active", read_first_line("/sys/devices/system/cpu/smt/active"));
  field("intel_no_turbo", read_first_line("/sys/devices/system/cpu/intel_pstate/no_turbo"));
#elif defined(__APPLE__)
  auto sys_string = [](const char* name) {
    char buf[256] = {};
    std::size_t size = sizeof buf - 1;
    return sysctlbyname(name, buf, &size, nullptr, 0) == 0 ? std::string(buf) : std::string();
  };
  auto sys_int = [](const char* name) {
    std::int64_t value = 0;
    std::size_t size = sizeof value;
    return sysctlbyname(name, &value, &size, nullptr, 0) == 0 && value > 0
               ? std::to_string(value) : std::string();
  };
  field("cpu_model", sys_string("machdep.cpu.brand_string"));
  field("performance_cores", sys_int("hw.perflevel0.physicalcpu"));
  field("efficiency_cores", sys_int("hw.perflevel1.physicalcpu"));
  field("l1d_bytes", sys_int("hw.perflevel0.l1dcachesize"));
  field("l2_bytes", sys_int("hw.perflevel0.l2cachesize"));
  field("cache_line_bytes", sys_int("hw.cachelinesize"));
#endif
  m << sep << "\"payload_bytes\": " << sizeof(Item) << ", \"capacity\": " << kCapacity << "}";
  return m.str();
}


struct Result {
  LatencyHistogram response;
  LatencyHistogram service;
  std::uint64_t produced = 0;
  std::uint64_t consumed = 0;
  std::uint64_t max_producer_lag_ns = 0;
  std::uint64_t push_retries = 0;
  double measured_seconds = 0;
  bool order_ok = true;
  bool producer_pinned = false;
  bool consumer_pinned = false;
  ThreadStats producer_stats;
  ThreadStats consumer_stats;
};

template <class Queue, class Push, class Pop>
void run(const Options& o, const Timer& timer, Queue& queue, Push push, Pop pop,
         Result& r) {
  const bool scheduled = o.rate > 0;
  const std::uint64_t interval_ticks_x1024 =
      scheduled ? timer.from_ns(1e9 / o.rate * 1024.0) : 0;  // fixed point keeps the schedule exact
  const std::uint64_t warmup_ticks = timer.from_ns(o.warmup_seconds * 1e9);
  const std::uint64_t total_items =
      scheduled ? static_cast<std::uint64_t>(o.rate * (o.seconds + o.warmup_seconds))
                : static_cast<std::uint64_t>(50'000'000.0 * o.seconds);

  std::atomic<int> ready{0};
  std::atomic<bool> go{false};
  std::uint64_t start = 0;
  std::atomic<std::uint64_t> start_ticks{0};

  std::thread consumer([&] {
    r.consumer_pinned = pin_to(o.consumer_cpu);
    ready.fetch_add(1);
    while (!go.load(std::memory_order_acquire)) cpu_relax();
    const auto before = thread_stats();
    const std::uint64_t measure_from = start_ticks.load(std::memory_order_relaxed) + warmup_ticks;
    // Counters live on this thread's stack and are written back at the end:
    // sharing Result's cache lines with the producer cost 10x in throughput.
    std::uint64_t last_due = 0;
    std::uint64_t consumed = 0;
    bool order_ok = true;
    Item item;
    while (consumed < total_items) {
      if (!pop(queue, item)) {
        wait_once(o.wait);
        continue;
      }
      if (item.due < last_due) order_ok = false;
      last_due = item.due;
      ++consumed;
      if (!scheduled) continue;
      const std::uint64_t now = timer.now();
      if (item.due >= measure_from) {
        r.response.record(timer.to_ns(now > item.due ? now - item.due : 0));
        r.service.record(timer.to_ns(now > item.sent ? now - item.sent : 0));
      }
    }
    r.consumed = consumed;
    r.order_ok = order_ok;
    r.consumer_stats = delta(before, thread_stats());
  });

  std::thread producer([&] {
    r.producer_pinned = pin_to(o.producer_cpu);
    ready.fetch_add(1);
    while (!go.load(std::memory_order_acquire)) cpu_relax();
    const auto before = thread_stats();
    const std::uint64_t t0 = start_ticks.load(std::memory_order_relaxed);
    std::uint64_t produced = 0;
    std::uint64_t retries = 0;
    std::uint64_t max_lag = 0;
    for (std::uint64_t i = 0; i < total_items; ++i) {
      if (!scheduled) {  // throughput mode: no timer reads on either side
        while (!push(queue, Item{i, i})) {
          ++retries;
          wait_once(o.wait);
        }
        ++produced;
        continue;
      }
      std::uint64_t now = timer.now();
      const std::uint64_t due = t0 + (i * interval_ticks_x1024) / 1024;
      while (now < due) {
        wait_once(o.wait);
        now = timer.now();
      }
      if (now - due > max_lag) max_lag = now - due;
      Item item{due, now};
      while (!push(queue, item)) {
        ++retries;
        wait_once(o.wait);
        item.sent = timer.now();
      }
      ++produced;
    }
    r.produced = produced;
    r.push_retries = retries;
    r.max_producer_lag_ns = max_lag;
    r.producer_stats = delta(before, thread_stats());
  });

  while (ready.load() < 2) std::this_thread::yield();
  g_alloc_armed.store(true);
  start = timer.now() + timer.from_ns(1e6);  // first item due 1 ms from now
  start_ticks.store(start, std::memory_order_relaxed);
  go.store(true, std::memory_order_release);
  producer.join();
  consumer.join();
  r.measured_seconds = static_cast<double>(timer.to_ns(timer.now() - start)) / 1e9;
  g_alloc_armed.store(false);
  r.max_producer_lag_ns = timer.to_ns(r.max_producer_lag_ns);
}

// Records the gap between consecutive timer reads on one pinned thread. Any gap
// well above the read cost is time the thread did not run: an interrupt, a
// preemption, or the hypervisor running something else on this vCPU.
void hiccups(const Options& o, const Timer& timer, Result& r) {
  r.consumer_pinned = pin_to(o.consumer_cpu);
  const auto before = thread_stats();
  g_alloc_armed.store(true);
  const std::uint64_t start = timer.now();
  const std::uint64_t end = start + timer.from_ns(o.seconds * 1e9);
  std::uint64_t previous = start;
  std::uint64_t lost = 0;
  const std::uint64_t floor = timer.from_ns(1000.0);  // gaps over 1 us count as lost time
  for (std::uint64_t now = timer.now(); now < end; now = timer.now()) {
    const std::uint64_t gap = now - previous;
    r.response.record(timer.to_ns(gap));
    if (gap > floor) {
      lost += gap;
      r.service.record(timer.to_ns(gap));
    }
    previous = now;
  }
  g_alloc_armed.store(false);
  r.consumer_stats = delta(before, thread_stats());
  r.measured_seconds = o.seconds;
  r.max_producer_lag_ns = timer.to_ns(lost);  // reported as lost_ns below
}

void print_hist(std::ostream& out, const char* name, const LatencyHistogram& h) {
  out << "    \"" << name << "\": {\"count\": " << h.count()
      << ", \"p50_ns\": " << h.percentile(0.50) << ", \"p90_ns\": " << h.percentile(0.90)
      << ", \"p99_ns\": " << h.percentile(0.99) << ", \"p99_9_ns\": " << h.percentile(0.999)
      << ", \"p99_99_ns\": " << h.percentile(0.9999) << ", \"max_ns\": " << h.max() << "}";
}

void print_stats(std::ostream& out, const char* name, const ThreadStats& s) {
  out << "    \"" << name << "\": {\"voluntary_switches\": " << s.voluntary_switches
      << ", \"involuntary_switches\": " << s.involuntary_switches
      << ", \"minor_faults\": " << s.minor_faults << ", \"major_faults\": " << s.major_faults
      << "}";
}

}  // namespace

int main(int argc, char** argv) {
  const Options o = parse(argc, argv);
  g_alloc_abort.store(o.alloc_abort);

  Timer timer;
  timer.kind = o.timer;
  const double ns_per_tick = calibrate_ns_per_tick();
  if (o.timer == TimerKind::tsc) timer.ns_per_tick = ns_per_tick;
  const double tsc_cost = read_cost_ns([] { return raw_ticks(); });
  const double steady_cost = read_cost_ns([] { return steady_ns(); });

  // Everything the threads touch is allocated and written before they start.
  using Spsc = peak_pulse::SpscRingBuffer<Item, kCapacity>;
  using Mpmc = peak_pulse::MpmcRingBuffer<Item, kCapacity>;
  auto result = std::make_unique<Result>();
  std::unique_ptr<Spsc> spsc;
  std::unique_ptr<Mpmc> mpmc;
  if (o.queue == "none") {
  } else if (o.queue == "spsc") {
    spsc = std::make_unique<Spsc>();
    Item scratch;
    for (std::size_t i = 0; i < kCapacity; ++i) (void)spsc->try_push(Item{});
    while (spsc->try_pop(scratch)) {}
  } else {
    mpmc = std::make_unique<Mpmc>();
    for (std::size_t i = 0; i < kCapacity; ++i) (void)mpmc->try_push(Item{});
    while (mpmc->try_pop()) {}
  }
  result->response.record(0);  // touch the pages, then reset by replacing
  result = std::make_unique<Result>();

  std::string mlock_status = "off";
#if defined(__linux__)
  if (o.mlock) {
    mlock_status = mlockall(MCL_CURRENT | MCL_FUTURE) == 0
                       ? "locked"
                       : std::string("failed: ") + std::strerror(errno);
  }
#else
  if (o.mlock) mlock_status = "unsupported on this platform";
#endif

  if (o.queue == "none") {
    hiccups(o, timer, *result);
  } else if (spsc) {
    run(o, timer, *spsc,
        [](Spsc& q, const Item& item) { return q.try_push(item); },
        [](Spsc& q, Item& out) { return q.try_pop(out); }, *result);
  } else {
    run(o, timer, *mpmc,
        [](Mpmc& q, const Item& item) { return q.try_push(item); },
        [](Mpmc& q, Item& out) {
          auto item = q.try_pop();
          if (!item) return false;
          out = *item;
          return true;
        },
        *result);
  }

  const Result& r = *result;
  const std::uint64_t allocations = g_alloc_count.load();
  const bool ok = o.queue == "none"
                      ? allocations == 0
                      : r.order_ok && r.produced == r.consumed && allocations == 0;

  std::ostringstream out;
  out << "{\n  \"tool\": \"peak_pulse_latency\",\n  \"label\": \"" << json_escape(o.label)
      << "\",\n  \"config\": {\"queue\": \"" << o.queue << "\", \"rate\": " << o.rate
      << ", \"seconds\": " << o.seconds << ", \"warmup_seconds\": " << o.warmup_seconds
      << ", \"wait\": \"" << (o.wait == WaitKind::spin ? "spin" : "yield")
      << "\", \"timer\": \"" << (o.timer == TimerKind::tsc ? "tsc" : "steady")
      << "\", \"cpus\": [" << o.producer_cpu << ", " << o.consumer_cpu
      << "], \"spsc_cache_line\": " << peak_pulse::spsc_cache_line_size << "},\n";
  out << "  \"build\": {\"optimized\": " << (kOptimized ? "true" : "false")
      << ", \"ndebug\": " << (kNdebug ? "true" : "false") << ", \"sanitizers\": \""
      << kSanitizers << "\", \"compiler\": \"" << json_escape(kCompiler)
      << "\", \"compiler_id\": \"" << json_escape(kCompilerId) << "\", \"flags\": \""
      << json_escape(kCxxFlags) << "\"},\n";
  out << "  \"machine\": " << machine_json() << ",\n";
  out << "  \"environment\": {";
#if defined(__linux__)
  utsname u{};
  uname(&u);
  out << "\"kernel\": \"" << json_escape(u.release) << "\", ";
  out << "\"clocksource\": \""
      << json_escape(read_first_line("/sys/devices/system/clocksource/clocksource0/current_clocksource"))
      << "\", \"thp\": \""
      << json_escape(read_first_line("/sys/kernel/mm/transparent_hugepage/enabled"))
      << "\", \"isolated_cpus\": \""
      << json_escape(read_first_line("/sys/devices/system/cpu/isolated"))
      << "\", \"governor_cpu0\": \""
      << json_escape(read_first_line("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor"))
      << "\", \"online_cpus\": \""
      << json_escape(read_first_line("/sys/devices/system/cpu/online"))
      << "\", \"numa_nodes\": \""
      << json_escape(read_first_line("/sys/devices/system/node/online")) << "\", ";
  if (o.producer_cpu >= 0) {
    const std::string path = "/sys/devices/system/cpu/cpu" + std::to_string(o.producer_cpu) +
                             "/topology/thread_siblings_list";
    out << "\"producer_cpu_siblings\": \"" << json_escape(read_first_line(path.c_str())) << "\", ";
  }
#endif
  out << "\"hardware_threads\": " << std::thread::hardware_concurrency()
      << ", \"mlock\": \"" << json_escape(mlock_status) << "\", \"producer_pinned\": "
      << (r.producer_pinned ? "true" : "false")
      << ", \"consumer_pinned\": " << (r.consumer_pinned ? "true" : "false") << "},\n";
  out << "  \"timer\": {\"serialized\": true, \"ns_per_tick\": " << ns_per_tick << ", \"tsc_read_ns\": " << tsc_cost
      << ", \"steady_clock_read_ns\": " << steady_cost << "},\n";
  out << "  \"results\": {\n";
  if (o.queue == "none") {
    print_hist(out, "timer_gaps", r.response);
    out << ",\n";
    print_hist(out, "stalls_over_1us", r.service);
    out << ",\n    \"lost_ns\": " << r.max_producer_lag_ns << ", \"lost_fraction\": "
        << static_cast<double>(r.max_producer_lag_ns) / (o.seconds * 1e9) << ",\n";
    print_stats(out, "thread", r.consumer_stats);
    out << "\n  },\n  \"ok\": " << (allocations == 0 ? "true" : "false") << "\n}\n";
  } else {
  print_hist(out, "response", r.response);
  out << ",\n";
  print_hist(out, "service", r.service);
  out << ",\n    \"items_per_second\": "
      << static_cast<double>(r.consumed) / (r.measured_seconds > 0 ? r.measured_seconds : 1)
      << ",\n    \"produced\": " << r.produced << ", \"consumed\": " << r.consumed
      << ", \"push_retries\": " << r.push_retries
      << ", \"max_producer_lag_ns\": " << r.max_producer_lag_ns
      << ", \"order_ok\": " << (r.order_ok ? "true" : "false")
      << ", \"hot_path_allocations\": " << allocations << ",\n";
  print_stats(out, "producer_thread", r.producer_stats);
  out << ",\n";
  print_stats(out, "consumer_thread", r.consumer_stats);
  out << "\n  },\n  \"ok\": " << (ok ? "true" : "false") << "\n}\n";
  }

  const std::string text = out.str();
  std::fputs(text.c_str(), stdout);
  if (!o.json.empty()) {
    std::ofstream file(o.json);
    file << text;
    if (!file) {
      std::fprintf(stderr, "cannot write %s\n", o.json.c_str());
      return 1;
    }
  }
  return ok ? 0 : 1;
}
