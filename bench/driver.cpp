#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <mutex>
#include <poll.h>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

namespace {

constexpr std::size_t kRequestSize = 32;
constexpr std::size_t kAckSize = 12;
constexpr std::uint8_t kVersion = 1;

using Frame = std::array<std::uint8_t, kRequestSize>;
using Clock = std::chrono::steady_clock;

std::uint32_t read_u32(const std::uint8_t* data) {
  return static_cast<std::uint32_t>(data[0]) |
         (static_cast<std::uint32_t>(data[1]) << 8) |
         (static_cast<std::uint32_t>(data[2]) << 16) |
         (static_cast<std::uint32_t>(data[3]) << 24);
}

void write_u32(std::uint8_t* data, std::uint32_t value) {
  data[0] = static_cast<std::uint8_t>(value & 0xffU);
  data[1] = static_cast<std::uint8_t>((value >> 8) & 0xffU);
  data[2] = static_cast<std::uint8_t>((value >> 16) & 0xffU);
  data[3] = static_cast<std::uint8_t>((value >> 24) & 0xffU);
}

Frame encode_request(char type, std::uint32_t sequence, std::uint32_t order_id,
                     std::uint32_t price, std::uint32_t quantity,
                     const std::string& instrument) {
  Frame frame{};
  std::memcpy(frame.data(), "MENG", 4);
  frame[4] = kVersion;
  frame[5] = static_cast<std::uint8_t>(type);
  write_u32(frame.data() + 8, sequence);
  write_u32(frame.data() + 12, order_id);
  write_u32(frame.data() + 16, price);
  write_u32(frame.data() + 20, quantity);
  std::memcpy(frame.data() + 24, instrument.data(),
              std::min<std::size_t>(instrument.size(), 8));
  return frame;
}

std::array<std::uint8_t, kAckSize> encode_ack(std::uint32_t sequence,
                                             std::uint8_t status) {
  std::array<std::uint8_t, kAckSize> ack{};
  std::memcpy(ack.data(), "MACK", 4);
  ack[4] = kVersion;
  ack[5] = status;
  write_u32(ack.data() + 8, sequence);
  return ack;
}

bool send_all(int fd, const std::uint8_t* data, std::size_t length) {
  std::size_t offset = 0;
  while (offset < length) {
    const ssize_t sent = ::send(fd, data + offset, length - offset, MSG_NOSIGNAL);
    if (sent < 0) {
      if (errno == EINTR) {
        continue;
      }
      return false;
    }
    if (sent == 0) {
      return false;
    }
    offset += static_cast<std::size_t>(sent);
  }
  return true;
}

bool recv_all(int fd, std::uint8_t* data, std::size_t length) {
  std::size_t offset = 0;
  while (offset < length) {
    const ssize_t received = ::recv(fd, data + offset, length - offset, 0);
    if (received == 0) {
      return false;
    }
    if (received < 0) {
      if (errno == EINTR) {
        continue;
      }
      return false;
    }
    offset += static_cast<std::size_t>(received);
  }
  return true;
}

int connect_socket(const std::string& path) {
  if (path.size() >= sizeof(sockaddr_un{}.sun_path)) {
    return -1;
  }
  const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0) {
    return -1;
  }
  sockaddr_un address{};
  address.sun_family = AF_UNIX;
  std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
  if (::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
    ::close(fd);
    return -1;
  }
  return fd;
}

std::uint64_t now_ns() {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(
          Clock::now().time_since_epoch())
          .count());
}

std::uint64_t fnv1a(const std::vector<Frame>& frames, std::uint64_t hash) {
  for (const Frame& frame : frames) {
    for (std::uint8_t byte : frame) {
      hash ^= byte;
      hash *= 1099511628211ULL;
    }
  }
  return hash;
}

class Rng {
public:
  explicit Rng(std::uint64_t seed) : state_(seed) {}

  std::uint64_t next() {
    state_ += 0x9e3779b97f4a7c15ULL;
    std::uint64_t value = state_;
    value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ULL;
    value = (value ^ (value >> 27)) * 0x94d049bb133111ebULL;
    return value ^ (value >> 31);
  }

  std::uint32_t range(std::uint32_t bound) {
    return bound == 0 ? 0 : static_cast<std::uint32_t>(next() % bound);
  }

private:
  std::uint64_t state_;
};

class Generator {
public:
  Generator(std::uint32_t client, std::uint32_t symbols, std::uint64_t seed)
      : rng_(seed ^ (0x9e3779b97f4a7c15ULL * (client + 1ULL))),
        symbols_(symbols),
        next_id_(1U + client * 1000000U) {}

  Frame next() {
    ++sequence_;
    const std::uint32_t roll = rng_.range(100);
    if (roll < 20 && !cancelable_.empty()) {
      const std::size_t index = rng_.range(static_cast<std::uint32_t>(cancelable_.size()));
      const auto target = cancelable_[index];
      cancelable_.erase(cancelable_.begin() + static_cast<std::ptrdiff_t>(index));
      return encode_request('C', sequence_, target.second, 0, 0, target.first);
    }

    const std::string symbol = symbol_for(rng_.range(symbols_));
    const bool buy = (rng_.next() & 1ULL) == 0;
    const std::uint32_t id = next_id_++;
    if (roll < 65) {
      const std::uint32_t offset = 1 + rng_.range(12);
      const std::uint32_t price = buy ? 10000 - offset : 10000 + offset;
      const std::uint32_t quantity = 1 + rng_.range(100);
      cancelable_.emplace_back(symbol, id);
      return encode_request(buy ? 'B' : 'S', sequence_, id, price, quantity, symbol);
    }

    const std::uint32_t price = buy ? 10050 : 9950;
    const std::uint32_t quantity = 1 + rng_.range(100);
    return encode_request(buy ? 'B' : 'S', sequence_, id, price, quantity, symbol);
  }

private:
  std::string symbol_for(std::uint32_t index) const {
    if (symbols_ == 1) {
      return "HOT";
    }
    char buffer[16]{};
    std::snprintf(buffer, sizeof(buffer), "S%02u", index);
    return buffer;
  }

  Rng rng_;
  std::uint32_t symbols_;
  std::uint32_t next_id_;
  std::uint32_t sequence_{0};
  std::deque<std::pair<std::string, std::uint32_t>> cancelable_;
};

struct Config {
  std::uint32_t clients{1};
  std::uint32_t ops{30000};
  std::uint32_t warmup{2000};
  std::uint32_t symbols{1};
  std::uint64_t seed{20261230};
};

std::vector<std::vector<Frame>> make_traces(const Config& config) {
  std::vector<std::vector<Frame>> traces;
  traces.reserve(config.clients);
  for (std::uint32_t client = 0; client < config.clients; ++client) {
    Generator generator(client, config.symbols, config.seed);
    std::vector<Frame> frames;
    frames.reserve(config.warmup + config.ops);
    for (std::uint32_t i = 0; i < config.warmup + config.ops; ++i) {
      frames.push_back(generator.next());
    }
    traces.push_back(std::move(frames));
  }
  return traces;
}

struct LatencySummary {
  std::uint64_t minimum{0};
  std::uint64_t p50{0};
  std::uint64_t p90{0};
  std::uint64_t p99{0};
  std::uint64_t p999{0};
  std::uint64_t maximum{0};
  double mean{0};
};

std::uint64_t percentile(const std::vector<std::uint64_t>& sorted, double percent) {
  if (sorted.empty()) {
    return 0;
  }
  const double rank = std::ceil(percent / 100.0 * static_cast<double>(sorted.size()));
  std::size_t index = 0;
  if (rank > 1.0) {
    index = static_cast<std::size_t>(rank - 1.0);
  }
  if (index >= sorted.size()) {
    index = sorted.size() - 1;
  }
  return sorted[index];
}

LatencySummary summarize_latency(std::vector<std::uint64_t>& samples) {
  LatencySummary summary;
  if (samples.empty()) {
    return summary;
  }
  std::sort(samples.begin(), samples.end());
  summary.minimum = samples.front();
  summary.p50 = percentile(samples, 50.0);
  summary.p90 = percentile(samples, 90.0);
  summary.p99 = percentile(samples, 99.0);
  summary.p999 = percentile(samples, 99.9);
  summary.maximum = samples.back();
  long double total = 0;
  for (const std::uint64_t sample : samples) {
    total += static_cast<long double>(sample);
  }
  summary.mean = static_cast<double>(total / static_cast<long double>(samples.size()));
  return summary;
}

const char* status_names[6] = {"OK",       "CANCELLED", "NOT_FOUND",
                               "NOT_OWNER", "DUPLICATE_ID", "INVALID"};

struct SharedRun {
  std::mutex gate_mutex;
  std::condition_variable gate;
  int ready{0};
  bool start{false};
  std::atomic<bool> abort{false};
  std::string error;
};

void set_error(SharedRun& shared, const std::string& message) {
  {
    std::lock_guard<std::mutex> lock(shared.gate_mutex);
    if (!shared.abort.load(std::memory_order_relaxed)) {
      shared.error = message;
    }
    shared.abort.store(true, std::memory_order_release);
  }
  shared.gate.notify_all();
}

struct WorkerResult {
  std::vector<std::uint64_t> latencies;
  std::array<std::uint64_t, 6> status_counts{};
  std::uint64_t finish_ns{0};
  bool ok{false};
};

bool exchange_one(int fd, const Frame& frame, std::uint32_t& status) {
  std::array<std::uint8_t, kAckSize> ack{};
  if (!send_all(fd, frame.data(), frame.size()) ||
      !recv_all(fd, ack.data(), ack.size())) {
    return false;
  }
  if (std::memcmp(ack.data(), "MACK", 4) != 0 || ack[4] != kVersion ||
      ack[6] != 0 || ack[7] != 0) {
    return false;
  }
  const std::uint32_t expected_sequence = read_u32(frame.data() + 8);
  if (read_u32(ack.data() + 8) != expected_sequence) {
    return false;
  }
  status = ack[5];
  if (status > 5) {
    return false;
  }
  const char type = static_cast<char>(frame[5]);
  if (type == 'B' || type == 'S') {
    return status == 0;
  }
  if (type == 'C') {
    return status == 1 || status == 2;
  }
  return false;
}

void write_json(std::ostream& output, const Config& config, std::uint64_t digest,
                std::uint64_t total_ops, std::uint64_t elapsed_ns,
                const LatencySummary& latency,
                const std::array<std::uint64_t, 6>& status_counts) {
  const double seconds = static_cast<double>(elapsed_ns) / 1e9;
  const double throughput =
      seconds > 0 ? static_cast<double>(total_ops) / seconds : 0.0;
  output << std::fixed << std::setprecision(3);
  output << "{\n";
  output << "  \"clients\": " << config.clients << ",\n";
  output << "  \"ops_per_client\": " << config.ops << ",\n";
  output << "  \"warmup_per_client\": " << config.warmup << ",\n";
  output << "  \"symbols\": " << config.symbols << ",\n";
  output << "  \"seed\": " << config.seed << ",\n";
  output << "  \"trace_digest\": \"fnv1a64:0x" << std::hex << std::setw(16)
         << std::setfill('0') << digest << std::dec << "\",\n";
  output << "  \"total_ops\": " << total_ops << ",\n";
  output << "  \"elapsed_ns\": " << elapsed_ns << ",\n";
  output << "  \"throughput_ops_s\": " << throughput << ",\n";
  output << "  \"latency_ns\": {\n";
  output << "    \"min\": " << latency.minimum << ",\n";
  output << "    \"p50\": " << latency.p50 << ",\n";
  output << "    \"p90\": " << latency.p90 << ",\n";
  output << "    \"p99\": " << latency.p99 << ",\n";
  output << "    \"p999\": " << latency.p999 << ",\n";
  output << "    \"max\": " << latency.maximum << ",\n";
  output << "    \"mean\": " << std::setprecision(1) << latency.mean << "\n";
  output << std::setprecision(3);
  output << "  },\n";
  output << "  \"status_counts\": {";
  for (std::size_t i = 0; i < status_counts.size(); ++i) {
    if (i != 0) {
      output << ", ";
    }
    output << "\"" << status_names[i] << "\": " << status_counts[i];
  }
  output << "},\n";
  output << "  \"request_bytes\": " << kRequestSize << ",\n";
  output << "  \"response_bytes\": " << kAckSize << "\n";
  output << "}\n";
}

void print_usage(const char* program) {
  std::cerr
      << "usage: " << program << " --socket PATH [--clients N] [--ops N] "
         "[--warmup N] [--symbols N] [--seed N] [--output FILE]\n"
      << "       " << program << " --emit-trace FILE [--clients N] [--ops N] "
         "[--warmup N] [--symbols N] [--seed N]\n"
      << "       " << program << " --noop-server --socket PATH\n";
}

void run_client(std::size_t index, const Config& config,
                const std::vector<std::vector<Frame>>& traces,
                const std::string& socket_path, SharedRun& shared,
                std::vector<WorkerResult>& results) {
  const int fd = connect_socket(socket_path);
  if (fd < 0) {
    set_error(shared, "client " + std::to_string(index) + ": connect failed");
    return;
  }
  const auto& frames = traces[index];
  std::uint32_t status = 0;
  for (std::size_t i = 0; i < config.warmup; ++i) {
    if (!exchange_one(fd, frames[i], status)) {
      set_error(shared, "client " + std::to_string(index) + ": warmup exchange failed");
      ::close(fd);
      return;
    }
  }
  {
    std::unique_lock<std::mutex> lock(shared.gate_mutex);
    ++shared.ready;
    shared.gate.notify_all();
    shared.gate.wait(lock, [&] { return shared.start || shared.abort.load(); });
    if (shared.abort.load()) {
      ::close(fd);
      return;
    }
  }

  WorkerResult result;
  result.latencies.reserve(config.ops);
  const std::size_t begin = config.warmup;
  const std::size_t end = begin + config.ops;
  for (std::size_t i = begin; i < end; ++i) {
    if (shared.abort.load(std::memory_order_relaxed)) {
      ::close(fd);
      return;
    }
    const std::uint64_t start = now_ns();
    if (!exchange_one(fd, frames[i], status)) {
      set_error(shared, "client " + std::to_string(index) + ": timed exchange failed");
      ::close(fd);
      return;
    }
    const std::uint64_t finish = now_ns();
    result.latencies.push_back(finish - start);
    ++result.status_counts[status];
  }
  result.finish_ns = now_ns();
  result.ok = true;
  ::close(fd);
  results[index] = std::move(result);
}

int run_benchmark(const Config& config, const std::string& socket_path,
                  const std::string& output_path) {
  if (config.clients == 0 || config.ops == 0 || config.symbols == 0 ||
      config.symbols > 9999 || config.ops + config.warmup > 1000000) {
    std::cerr << "invalid benchmark configuration\n";
    return 2;
  }
  const auto traces = make_traces(config);
  std::uint64_t digest = 14695981039346656037ULL;
  for (const auto& frames : traces) {
    digest = fnv1a(frames, digest);
  }

  SharedRun shared;
  std::uint64_t start_ns = 0;
  std::vector<WorkerResult> results(config.clients);
  std::vector<std::thread> threads;
  threads.reserve(config.clients);
  for (std::uint32_t client = 0; client < config.clients; ++client) {
    threads.emplace_back(run_client, client, std::cref(config),
                         std::cref(traces), std::cref(socket_path),
                         std::ref(shared), std::ref(results));
  }

  {
    std::unique_lock<std::mutex> lock(shared.gate_mutex);
    shared.gate.wait(lock, [&] {
      return shared.ready == static_cast<int>(config.clients) ||
             shared.abort.load();
    });
    if (!shared.abort.load()) {
      start_ns = now_ns();
      shared.start = true;
    }
  }
  shared.gate.notify_all();
  for (auto& thread : threads) {
    thread.join();
  }
  if (shared.abort.load()) {
    std::cerr << "benchmark failed: " << shared.error << '\n';
    return 1;
  }

  std::uint64_t finish_ns = 0;
  std::vector<std::uint64_t> samples;
  samples.reserve(static_cast<std::size_t>(config.clients) * config.ops);
  std::array<std::uint64_t, 6> status_counts{};
  for (const auto& result : results) {
    if (!result.ok) {
      std::cerr << "benchmark failed: a worker did not finish\n";
      return 1;
    }
    finish_ns = std::max(finish_ns, result.finish_ns);
    samples.insert(samples.end(), result.latencies.begin(), result.latencies.end());
    for (std::size_t i = 0; i < status_counts.size(); ++i) {
      status_counts[i] += result.status_counts[i];
    }
  }
  const std::uint64_t total_ops =
      static_cast<std::uint64_t>(config.clients) * config.ops;
  if (samples.size() != total_ops || finish_ns <= start_ns) {
    std::cerr << "benchmark failed: incomplete samples\n";
    return 1;
  }
  const auto latency = summarize_latency(samples);
  const std::uint64_t elapsed_ns = finish_ns - start_ns;

  if (output_path.empty()) {
    write_json(std::cout, config, digest, total_ops, elapsed_ns, latency,
               status_counts);
  } else {
    std::ofstream output(output_path);
    if (!output) {
      std::cerr << "cannot open output file: " << output_path << '\n';
      return 1;
    }
    write_json(output, config, digest, total_ops, elapsed_ns, latency,
               status_counts);
  }
  return 0;
}

int run_emit_trace(const Config& config, const std::string& trace_path) {
  if (config.clients == 0 || config.symbols == 0 || config.symbols > 9999 ||
      config.ops + config.warmup > 1000000) {
    std::cerr << "invalid trace configuration\n";
    return 2;
  }
  const auto traces = make_traces(config);
  std::ofstream output(trace_path, std::ios::binary);
  if (!output) {
    std::cerr << "cannot open trace file: " << trace_path << '\n';
    return 1;
  }
  for (const auto& frames : traces) {
    for (const auto& frame : frames) {
      output.write(reinterpret_cast<const char*>(frame.data()),
                   static_cast<std::streamsize>(frame.size()));
    }
  }
  return output ? 0 : 1;
}

volatile std::sig_atomic_t g_stop_noop = 0;

void handle_noop_signal(int) { g_stop_noop = 1; }

void handle_noop_client(int fd) {
  Frame frame{};
  while (recv_all(fd, frame.data(), frame.size())) {
    // Return a type-appropriate status without touching any book state.
    const std::uint8_t status = frame[5] == 'C' ? 1 : 0;
    const auto ack = encode_ack(read_u32(frame.data() + 8), status);
    if (!send_all(fd, ack.data(), ack.size())) {
      break;
    }
  }
  ::close(fd);
}

int run_noop_server(const std::string& socket_path) {
  if (socket_path.size() >= sizeof(sockaddr_un{}.sun_path)) {
    std::cerr << "socket path is too long\n";
    return 1;
  }
  ::unlink(socket_path.c_str());
  const int listener = ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
  if (listener < 0) {
    std::cerr << "noop socket failed\n";
    return 1;
  }
  sockaddr_un address{};
  address.sun_family = AF_UNIX;
  std::memcpy(address.sun_path, socket_path.c_str(), socket_path.size() + 1);
  if (::bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 ||
      ::listen(listener, 128) != 0) {
    std::cerr << "noop bind/listen failed\n";
    ::close(listener);
    return 1;
  }

  struct sigaction action {};
  action.sa_handler = handle_noop_signal;
  sigemptyset(&action.sa_mask);
  sigaction(SIGINT, &action, nullptr);
  sigaction(SIGTERM, &action, nullptr);
  signal(SIGPIPE, SIG_IGN);

  while (!g_stop_noop) {
    pollfd descriptor{};
    descriptor.fd = listener;
    descriptor.events = POLLIN;
    const int ready = ::poll(&descriptor, 1, 100);
    if (ready <= 0) {
      continue;
    }
    while (true) {
      const int client = ::accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
      if (client < 0) {
        break;
      }
      std::thread(handle_noop_client, client).detach();
    }
  }
  ::close(listener);
  ::unlink(socket_path.c_str());
  return 0;
}

bool parse_u32(const std::string& text, std::uint32_t& value) {
  try {
    std::size_t consumed = 0;
    const unsigned long parsed = std::stoul(text, &consumed);
    if (consumed != text.size() || parsed > std::numeric_limits<std::uint32_t>::max()) {
      return false;
    }
    value = static_cast<std::uint32_t>(parsed);
    return true;
  } catch (...) {
    return false;
  }
}

bool parse_u64(const std::string& text, std::uint64_t& value) {
  try {
    std::size_t consumed = 0;
    const unsigned long long parsed = std::stoull(text, &consumed);
    if (consumed != text.size()) {
      return false;
    }
    value = static_cast<std::uint64_t>(parsed);
    return true;
  } catch (...) {
    return false;
  }
}

} // namespace

int main(int argc, char* argv[]) {
  Config config;
  std::string socket_path;
  std::string output_path;
  std::string emit_trace_path;
  bool noop_server = false;

  for (int i = 1; i < argc; ++i) {
    const std::string argument = argv[i];
    auto require_value = [&]() -> const char* {
      if (i + 1 >= argc) {
        print_usage(argv[0]);
        std::exit(2);
      }
      return argv[++i];
    };
    if (argument == "--socket") {
      socket_path = require_value();
    } else if (argument == "--output") {
      output_path = require_value();
    } else if (argument == "--emit-trace") {
      emit_trace_path = require_value();
    } else if (argument == "--noop-server") {
      noop_server = true;
    } else if (argument == "--clients") {
      if (!parse_u32(require_value(), config.clients)) {
        return 2;
      }
    } else if (argument == "--ops") {
      if (!parse_u32(require_value(), config.ops)) {
        return 2;
      }
    } else if (argument == "--warmup") {
      if (!parse_u32(require_value(), config.warmup)) {
        return 2;
      }
    } else if (argument == "--symbols") {
      if (!parse_u32(require_value(), config.symbols)) {
        return 2;
      }
    } else if (argument == "--seed") {
      if (!parse_u64(require_value(), config.seed)) {
        return 2;
      }
    } else if (argument == "--help" || argument == "-h") {
      print_usage(argv[0]);
      return 0;
    } else {
      print_usage(argv[0]);
      return 2;
    }
  }

  if (noop_server) {
    if (socket_path.empty()) {
      print_usage(argv[0]);
      return 2;
    }
    return run_noop_server(socket_path);
  }
  if (!emit_trace_path.empty()) {
    return run_emit_trace(config, emit_trace_path);
  }
  if (socket_path.empty()) {
    print_usage(argv[0]);
    return 2;
  }
  return run_benchmark(config, socket_path, output_path);
}
