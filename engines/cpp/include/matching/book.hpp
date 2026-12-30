#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <map>
#include <unordered_map>

#include "matching/types.hpp"

namespace matching {

struct NewOrder {
  OrderId id{};
  Side side{};
  Price price{};
  Quantity quantity{};
  SessionId owner{};
};

// A single instrument's order book. The caller serializes access to a Book.
class Book {
public:
  CommandResult add(const NewOrder& order);
  CommandResult cancel(OrderId id, SessionId owner);

  [[nodiscard]] bool empty() const { return index_.empty(); }
  [[nodiscard]] std::size_t size() const { return index_.size(); }
  [[nodiscard]] bool contains(OrderId id) const {
    return index_.find(id) != index_.end();
  }

  // Checks index/queue/level consistency. Not synchronized; tests hold the
  // instrument lock or use the book single-threaded.
  [[nodiscard]] bool validate() const;

private:
  struct RestingOrder {
    OrderId id{};
    Price price{};
    Quantity remaining{};
    SessionId owner{};
    ExecutionId execution_id{1};
  };

  using OrderList = std::list<RestingOrder>;
  using BidLevels = std::map<Price, OrderList, std::greater<Price>>;
  using AskLevels = std::map<Price, OrderList>;

  struct Location {
    Side side{};
    Price price{};
    OrderList::iterator it{};
  };

  template <typename Levels>
  void add_to_level(Levels& levels, const NewOrder& order, Quantity remaining,
                    std::vector<Event>& events);

  template <typename Levels>
  void match(Levels& opposite, const NewOrder& incoming, Quantity& remaining,
             std::vector<Event>& events);

  template <typename Levels>
  static void erase_resting(Levels& levels, Price price, Location& location);

  BidLevels bids_;
  AskLevels asks_;
  std::unordered_map<OrderId, Location> index_;
};

} // namespace matching
