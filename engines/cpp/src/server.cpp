#include "matching/server.hpp"

#include <cerrno>
#include <cstring>
#include <iostream>
#include <poll.h>
#include <signal.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <utility>

#include "matching/protocol.hpp"

namespace matching {
namespace {

bool recv_exact(int fd, std::uint8_t* data, std::size_t length) {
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

bool send_all(int fd, const std::uint8_t* data, std::size_t length) {
  std::size_t offset = 0;
  while (offset < length) {
    const ssize_t sent =
        ::send(fd, data + offset, length - offset, MSG_NOSIGNAL);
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

} // namespace

Server::Server(std::string socket_path) : socket_path_(std::move(socket_path)) {}

Server::~Server() {
  close_listener();
  stop_clients();
  if (signal_fd_ >= 0) {
    ::close(signal_fd_);
    signal_fd_ = -1;
  }
  unlink_socket();
}

int Server::create_signal_fd() {
  sigset_t mask;
  sigemptyset(&mask);
  sigaddset(&mask, SIGINT);
  sigaddset(&mask, SIGTERM);
  if (pthread_sigmask(SIG_BLOCK, &mask, nullptr) != 0) {
    std::cerr << "failed to block termination signals\n";
    return -1;
  }
  signal_fd_ = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
  if (signal_fd_ < 0) {
    std::cerr << "signalfd: " << std::strerror(errno) << '\n';
  }
  return signal_fd_;
}

int Server::create_listener() {
  if (socket_path_.size() >= sizeof(sockaddr_un{}.sun_path)) {
    std::cerr << "socket path is too long\n";
    return -1;
  }

  ::unlink(socket_path_.c_str());
  listen_fd_ = ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
  if (listen_fd_ < 0) {
    std::cerr << "socket: " << std::strerror(errno) << '\n';
    return -1;
  }

  sockaddr_un address{};
  address.sun_family = AF_UNIX;
  std::memcpy(address.sun_path, socket_path_.c_str(), socket_path_.size() + 1);
  if (::bind(listen_fd_, reinterpret_cast<sockaddr*>(&address),
             sizeof(address)) != 0) {
    std::cerr << "bind: " << std::strerror(errno) << '\n';
    close_listener();
    return -1;
  }
  if (::listen(listen_fd_, 128) != 0) {
    std::cerr << "listen: " << std::strerror(errno) << '\n';
    close_listener();
    unlink_socket();
    return -1;
  }
  return listen_fd_;
}

int Server::run() {
  if (create_signal_fd() < 0) {
    return 1;
  }
  if (create_listener() < 0) {
    return 1;
  }

  pollfd descriptors[2]{};
  descriptors[0].fd = listen_fd_;
  descriptors[0].events = POLLIN;
  descriptors[1].fd = signal_fd_;
  descriptors[1].events = POLLIN;

  int exit_code = 0;
  while (!stopping_.load(std::memory_order_relaxed)) {
    reap_finished();
    const int ready = ::poll(descriptors, 2, -1);
    if (ready < 0) {
      if (errno == EINTR) {
        continue;
      }
      std::cerr << "poll: " << std::strerror(errno) << '\n';
      exit_code = 1;
      break;
    }

    if ((descriptors[1].revents & POLLIN) != 0) {
      signalfd_siginfo information{};
      while (::read(signal_fd_, &information, sizeof(information)) > 0) {
      }
      stopping_.store(true, std::memory_order_relaxed);
      break;
    }

    if ((descriptors[0].revents & POLLIN) != 0) {
      while (true) {
        const int client_fd =
            ::accept4(listen_fd_, nullptr, nullptr, SOCK_CLOEXEC);
        if (client_fd < 0) {
          if (errno == EINTR) {
            continue;
          }
          if (errno == EAGAIN || errno == EWOULDBLOCK) {
            break;
          }
          std::cerr << "accept: " << std::strerror(errno) << '\n';
          exit_code = 1;
          stopping_.store(true, std::memory_order_relaxed);
          break;
        }

        const SessionId session =
            next_session_.fetch_add(1, std::memory_order_relaxed);
        auto* done = new std::atomic<bool>(false);
        Client client;
        client.fd = client_fd;
        client.done = done;
        client.thread = std::thread(
            [this, client_fd, session, done] {
              handle_connection(client_fd, session, done);
              // Signal EOF to the peer immediately; main owns and closes the
              // descriptor when it reaps the finished thread.
              ::shutdown(client_fd, SHUT_RDWR);
              done->store(true, std::memory_order_release);
            });
        std::lock_guard<std::mutex> lock(clients_mutex_);
        clients_.push_back(std::move(client));
      }
    }
  }

  close_listener();
  stop_clients();
  if (signal_fd_ >= 0) {
    ::close(signal_fd_);
    signal_fd_ = -1;
  }
  unlink_socket();
  return exit_code;
}

void Server::handle_connection(int fd, SessionId session,
                               std::atomic<bool>* /*done*/) {
  protocol::RequestBytes bytes{};
  while (recv_exact(fd, bytes.data(), bytes.size())) {
    auto decoded = protocol::decode_request(bytes);
    if (!decoded.header_ok) {
      return;
    }

    Status status = Status::Invalid;
    if (decoded.valid) {
      const auto& request = decoded.request;
      if (request.type == 'B' || request.type == 'S') {
        const Side side = request.type == 'B' ? Side::Buy : Side::Sell;
        status = exchange_
                     .add(session, request.instrument, side, request.order_id,
                          request.price, request.quantity)
                     .status;
      } else if (request.type == 'C') {
        status = exchange_.cancel(session, request.instrument,
                                  request.order_id)
                     .status;
      }
    }

    const auto ack = protocol::encode_ack(decoded.sequence, status);
    if (!send_all(fd, ack.data(), ack.size())) {
      return;
    }
  }
}

void Server::reap_finished() {
  std::lock_guard<std::mutex> lock(clients_mutex_);
  for (std::size_t i = 0; i < clients_.size();) {
    if (!clients_[i].done->load(std::memory_order_acquire)) {
      ++i;
      continue;
    }
    clients_[i].thread.join();
    ::close(clients_[i].fd);
    delete clients_[i].done;
    clients_.erase(clients_.begin() + static_cast<std::ptrdiff_t>(i));
  }
}

void Server::stop_clients() {
  std::lock_guard<std::mutex> lock(clients_mutex_);
  for (auto& client : clients_) {
    ::shutdown(client.fd, SHUT_RDWR);
  }
  for (auto& client : clients_) {
    if (client.thread.joinable()) {
      client.thread.join();
    }
    ::close(client.fd);
    delete client.done;
  }
  clients_.clear();
}

void Server::close_listener() {
  if (listen_fd_ >= 0) {
    ::close(listen_fd_);
    listen_fd_ = -1;
  }
}

void Server::unlink_socket() {
  if (!socket_path_.empty()) {
    ::unlink(socket_path_.c_str());
  }
}

} // namespace matching
