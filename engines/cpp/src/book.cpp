#include "matching/book.hpp"

#include <algorithm>
#include <utility>

namespace matching {

CommandResult Book::add(const NewOrder& order) {
  if (order.quantity == 0) {
    return {Status::Invalid, {}};
  }
  if (index_.find(order.id) != index_.end()) {
    return {Status::DuplicateId, {}};
  }

  Quantity remaining = order.quantity;
  CommandResult result{Status::Ok, {}};

  if (order.side == Side::Buy) {
    match(asks_, order, remaining, result.events);
    if (remaining > 0) {
      add_to_level(bids_, order, remaining, result.events);
    }
  } else {
    match(bids_, order, remaining, result.events);
    if (remaining > 0) {
      add_to_level(asks_, order, remaining, result.events);
    }
  }
  return result;
}

CommandResult Book::cancel(OrderId id, SessionId owner) {
  auto index_it = index_.find(id);
  if (index_it == index_.end()) {
    return {Status::NotFound, {}};
  }
  Location location = index_it->second;
  RestingOrder& resting = *location.it;
  if (resting.owner != owner) {
    return {Status::NotOwner, {}};
  }

  Event event{EventType::Cancelled, resting.id, 0, 0, resting.price,
              resting.remaining, location.side, resting.owner};

  if (location.side == Side::Buy) {
    erase_resting(bids_, location.price, location);
  } else {
    erase_resting(asks_, location.price, location);
  }
  index_.erase(index_it);
  return {Status::Cancelled, {std::move(event)}};
}

template <typename Levels>
void Book::match(Levels& opposite, const NewOrder& incoming, Quantity& remaining,
                 std::vector<Event>& events) {
  while (remaining > 0 && !opposite.empty()) {
    auto level_it = opposite.begin();
    const Price resting_price = level_it->first;

    const bool crosses =
        incoming.side == Side::Buy ? incoming.price >= resting_price
                                   : incoming.price <= resting_price;
    if (!crosses) {
      break;
    }

    OrderList& fifo = level_it->second;
    auto resting_it = fifo.begin();
    RestingOrder& resting = *resting_it;
    const Quantity traded = std::min(remaining, resting.remaining);

    events.push_back(Event{EventType::Executed,
                           resting.id,
                           incoming.id,
                           resting.execution_id,
                           resting.price,
                           traded,
                           incoming.side == Side::Buy ? Side::Sell : Side::Buy,
                           resting.owner});

    remaining -= traded;
    resting.remaining -= traded;
    ++resting.execution_id;

    if (resting.remaining == 0) {
      index_.erase(resting.id);
      fifo.erase(resting_it);
      if (fifo.empty()) {
        opposite.erase(level_it);
      }
    }
  }
}

template <typename Levels>
void Book::add_to_level(Levels& levels, const NewOrder& order,
                        Quantity remaining, std::vector<Event>& events) {
  auto level_it = levels.try_emplace(order.price).first;
  OrderList& fifo = level_it->second;
  auto order_it = fifo.insert(
      fifo.end(), RestingOrder{order.id, order.price, remaining, order.owner, 1});
  index_.emplace(order.id, Location{order.side, order.price, order_it});
  events.push_back(Event{EventType::Added, order.id, 0, 0, order.price,
                         remaining, order.side, order.owner});
}

template <typename Levels>
void Book::erase_resting(Levels& levels, Price price, Location& location) {
  auto level_it = levels.find(price);
  OrderList& fifo = level_it->second;
  fifo.erase(location.it);
  if (fifo.empty()) {
    levels.erase(level_it);
  }
}

bool Book::validate() const {
  std::size_t indexed = 0;

  auto check_side = [&](const auto& levels, Side side) {
    for (const auto& [price, fifo] : levels) {
      if (fifo.empty()) {
        return false;
      }
      for (const RestingOrder& order : fifo) {
        if (order.price != price || order.remaining == 0 ||
            order.execution_id == 0) {
          return false;
        }
        auto it = index_.find(order.id);
        if (it == index_.end() || it->second.side != side ||
            it->second.price != price || &(*it->second.it) != &order) {
          return false;
        }
        ++indexed;
      }
    }
    return true;
  };

  if (!check_side(bids_, Side::Buy) || !check_side(asks_, Side::Sell)) {
    return false;
  }
  if (indexed != index_.size()) {
    return false;
  }
  if (!bids_.empty() && !asks_.empty() &&
      bids_.begin()->first >= asks_.begin()->first) {
    return false;
  }
  return true;
}

} // namespace matching
