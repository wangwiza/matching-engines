#pragma once

#include <cstddef>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>

#include "matching/book.hpp"

namespace matching {

// Shared-memory locking model: connection threads look up a shared instrument
// and mutate its book while holding that instrument's mutex.
class Exchange {
public:
  CommandResult add(SessionId owner, const std::string& symbol, Side side,
                    OrderId id, Price price, Quantity quantity);
  CommandResult cancel(SessionId owner, const std::string& symbol, OrderId id);

  [[nodiscard]] std::size_t instrument_count() const;
  [[nodiscard]] bool validate() const;

private:
  struct Instrument {
    std::mutex mutex;
    Book book;
  };

  std::shared_ptr<Instrument> get_or_create(const std::string& symbol);
  std::shared_ptr<Instrument> find(const std::string& symbol) const;

  mutable std::shared_mutex registry_mutex_;
  std::unordered_map<std::string, std::shared_ptr<Instrument>> instruments_;
};

} // namespace matching
