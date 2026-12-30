#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "matching/exchange.hpp"

namespace matching {

class Server {
public:
  explicit Server(std::string socket_path);
  ~Server();

  Server(const Server&) = delete;
  Server& operator=(const Server&) = delete;

  // Runs until SIGINT/SIGTERM or a fatal listener error. Returns 0 on signal.
  int run();

private:
  struct Client {
    int fd{-1};
    std::atomic<bool>* done{nullptr};
    std::thread thread;
  };

  int create_listener();
  int create_signal_fd();
  void handle_connection(int fd, SessionId session, std::atomic<bool>* done);
  void reap_finished();
  void stop_clients();
  void close_listener();
  void unlink_socket();

  std::string socket_path_;
  int listen_fd_{-1};
  int signal_fd_{-1};
  std::atomic<bool> stopping_{false};
  std::atomic<SessionId> next_session_{1};
  std::mutex clients_mutex_;
  std::vector<Client> clients_;
  Exchange exchange_;
};

} // namespace matching
