#include <iostream>
#include <string>

#include "matching/server.hpp"

namespace {

void print_usage(const char* program) {
  std::cerr << "usage: " << program << " --socket PATH\n";
}

} // namespace

int main(int argc, char* argv[]) {
  std::string socket_path;
  for (int i = 1; i < argc; ++i) {
    const std::string argument = argv[i];
    if (argument == "--socket" && i + 1 < argc) {
      socket_path = argv[++i];
    } else if (argument == "--help" || argument == "-h") {
      print_usage(argv[0]);
      return 0;
    } else {
      print_usage(argv[0]);
      return 2;
    }
  }
  if (socket_path.empty()) {
    print_usage(argv[0]);
    return 2;
  }

  matching::Server server(std::move(socket_path));
  return server.run();
}
