#include <chrono>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "matching/book.hpp"

namespace {

struct Decoded {
  matching::Book* book{nullptr};
  char type{};
  std::uint32_t id{};
  std::uint32_t price{};
  std::uint32_t quantity{};
};

std::uint32_t read_u32(const std::uint8_t* data) {
  return static_cast<std::uint32_t>(data[0]) |
         (static_cast<std::uint32_t>(data[1]) << 8) |
         (static_cast<std::uint32_t>(data[2]) << 16) |
         (static_cast<std::uint32_t>(data[3]) << 24);
}

void usage(const char* program) {
  std::cerr << "usage: " << program << " --trace FILE [--output FILE]\n";
}

} // namespace

int main(int argc, char* argv[]) {
  std::string trace_path;
  std::string output_path;
  for (int i = 1; i < argc; ++i) {
    const std::string argument = argv[i];
    if (argument == "--trace" && i + 1 < argc) {
      trace_path = argv[++i];
    } else if (argument == "--output" && i + 1 < argc) {
      output_path = argv[++i];
    } else {
      usage(argv[0]);
      return 2;
    }
  }
  if (trace_path.empty()) {
    usage(argv[0]);
    return 2;
  }

  std::ifstream input(trace_path, std::ios::binary);
  if (!input) {
    std::cerr << "cannot open trace file\n";
    return 1;
  }
  std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(input)),
                                  std::istreambuf_iterator<char>());
  if (bytes.empty() || bytes.size() % 32 != 0) {
    std::cerr << "trace file is empty or not a multiple of 32 bytes\n";
    return 1;
  }

  const std::size_t count = bytes.size() / 32;
  std::unordered_map<std::string, std::unique_ptr<matching::Book>> books;
  std::vector<Decoded> commands;
  commands.reserve(count);
  for (std::size_t i = 0; i < count; ++i) {
    const std::uint8_t* frame = bytes.data() + i * 32;
    std::size_t length = 0;
    while (length < 8 && frame[24 + length] != 0) {
      ++length;
    }
    const std::string symbol(reinterpret_cast<const char*>(frame + 24), length);
    auto& slot = books[symbol];
    if (!slot) {
      slot = std::make_unique<matching::Book>();
    }
    Decoded command;
    command.book = slot.get();
    command.type = static_cast<char>(frame[5]);
    command.id = read_u32(frame + 12);
    command.price = read_u32(frame + 16);
    command.quantity = read_u32(frame + 20);
    commands.push_back(command);
  }

  std::uint64_t accepted = 0;
  const auto start_time = std::chrono::steady_clock::now();
  for (const Decoded& command : commands) {
    if (command.type == 'B' || command.type == 'S') {
      const auto result = command.book->add(
          {command.id,
           command.type == 'B' ? matching::Side::Buy : matching::Side::Sell,
           command.price, command.quantity, 1});
      if (result.status == matching::Status::Ok) {
        ++accepted;
      }
    } else if (command.type == 'C') {
      (void)command.book->cancel(command.id, 1);
    }
  }
  const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
                           std::chrono::steady_clock::now() - start_time)
                           .count();
  const double ns_per_op =
      static_cast<double>(elapsed) / static_cast<double>(commands.size());
  const double ops_per_s = 1e9 / ns_per_op;

  std::ofstream file_output;
  std::ostream* output = &std::cout;
  if (!output_path.empty()) {
    file_output.open(output_path);
    if (!file_output) {
      std::cerr << "cannot open output file\n";
      return 1;
    }
    output = &file_output;
  }
  *output << std::fixed << std::setprecision(3);
  *output << "{\n";
  *output << "  \"trace_ops\": " << commands.size() << ",\n";
  *output << "  \"elapsed_ns\": " << elapsed << ",\n";
  *output << "  \"ns_per_op\": " << ns_per_op << ",\n";
  *output << "  \"ops_per_s\": " << ops_per_s << ",\n";
  *output << "  \"accepted_new_orders\": " << accepted << "\n";
  *output << "}\n";
  return 0;
}
