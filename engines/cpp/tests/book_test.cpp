#include <atomic>
#include <cstdint>
#include <exception>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "matching/book.hpp"
#include "matching/exchange.hpp"

namespace {

using namespace matching;

struct TestFailure : std::runtime_error {
  using std::runtime_error::runtime_error;
};

#define REQUIRE(condition)                                                     \
  do {                                                                         \
    if (!(condition)) {                                                        \
      throw TestFailure(std::string("REQUIRE failed: ") + #condition +         \
                        " at " + __FILE__ + ":" +                              \
                        std::to_string(__LINE__));                             \
    }                                                                          \
  } while (false)

void expect_added(const Event& event, OrderId id, Price price, Quantity qty,
                  Side side, SessionId owner) {
  REQUIRE(event.type == EventType::Added);
  REQUIRE(event.order_id == id);
  REQUIRE(event.incoming_id == 0);
  REQUIRE(event.price == price);
  REQUIRE(event.quantity == qty);
  REQUIRE(event.side == side);
  REQUIRE(event.owner == owner);
}

void expect_executed(const Event& event, OrderId resting_id,
                     OrderId incoming_id, ExecutionId execution_id,
                     Price price, Quantity qty, Side resting_side,
                     SessionId resting_owner) {
  REQUIRE(event.type == EventType::Executed);
  REQUIRE(event.order_id == resting_id);
  REQUIRE(event.incoming_id == incoming_id);
  REQUIRE(event.execution_id == execution_id);
  REQUIRE(event.price == price);
  REQUIRE(event.quantity == qty);
  REQUIRE(event.side == resting_side);
  REQUIRE(event.owner == resting_owner);
}

void expect_cancelled(const Event& event, OrderId id, Price price, Quantity qty,
                      Side side, SessionId owner) {
  REQUIRE(event.type == EventType::Cancelled);
  REQUIRE(event.order_id == id);
  REQUIRE(event.price == price);
  REQUIRE(event.quantity == qty);
  REQUIRE(event.side == side);
  REQUIRE(event.owner == owner);
}

NewOrder order(OrderId id, Side side, Price price, Quantity qty,
               SessionId owner = 1) {
  return NewOrder{id, side, price, qty, owner};
}

void empty_book() {
  Book book;
  REQUIRE(book.empty());
  REQUIRE(book.size() == 0);
  REQUIRE(book.validate());

  auto cancel = book.cancel(7, 1);
  REQUIRE(cancel.status == Status::NotFound);
  REQUIRE(cancel.events.empty());

  auto add = book.add(order(1, Side::Buy, 100, 10));
  REQUIRE(add.status == Status::Ok);
  REQUIRE(add.events.size() == 1);
  expect_added(add.events[0], 1, 100, 10, Side::Buy, 1);
  REQUIRE(!book.empty());
  REQUIRE(book.size() == 1);
  REQUIRE(book.validate());
}

void non_crossing_orders_rest() {
  Book book;
  REQUIRE(book.add(order(1, Side::Buy, 99, 5)).status == Status::Ok);
  auto sell = book.add(order(2, Side::Sell, 101, 7));
  REQUIRE(sell.status == Status::Ok);
  REQUIRE(sell.events.size() == 1);
  expect_added(sell.events[0], 2, 101, 7, Side::Sell, 1);
  REQUIRE(book.size() == 2);
  REQUIRE(book.validate());
}

void exact_fill_uses_resting_price() {
  Book book;
  book.add(order(1, Side::Sell, 100, 10, 7));
  auto result = book.add(order(2, Side::Buy, 105, 10, 9));
  REQUIRE(result.status == Status::Ok);
  REQUIRE(result.events.size() == 1);
  expect_executed(result.events[0], 1, 2, 1, 100, 10, Side::Sell, 7);
  REQUIRE(book.empty());
  REQUIRE(book.validate());
}

void incoming_partial_fill_rests_remainder() {
  Book book;
  book.add(order(1, Side::Sell, 100, 4, 7));
  auto result = book.add(order(2, Side::Buy, 100, 10, 9));
  REQUIRE(result.events.size() == 2);
  expect_executed(result.events[0], 1, 2, 1, 100, 4, Side::Sell, 7);
  expect_added(result.events[1], 2, 100, 6, Side::Buy, 9);
  REQUIRE(book.size() == 1);
  REQUIRE(book.contains(2));
  REQUIRE(book.validate());

  auto cancel = book.cancel(2, 9);
  REQUIRE(cancel.status == Status::Cancelled);
  REQUIRE(cancel.events.size() == 1);
  expect_cancelled(cancel.events[0], 2, 100, 6, Side::Buy, 9);
  REQUIRE(book.validate());
}

void resting_partial_fill_keeps_priority() {
  Book book;
  book.add(order(1, Side::Sell, 100, 5, 10));
  book.add(order(2, Side::Sell, 100, 5, 11));
  REQUIRE(book.validate());

  auto first = book.add(order(3, Side::Buy, 100, 3, 20));
  REQUIRE(first.events.size() == 1);
  expect_executed(first.events[0], 1, 3, 1, 100, 3, Side::Sell, 10);
  REQUIRE(book.contains(1));
  REQUIRE(book.contains(2));
  REQUIRE(book.validate());

  auto second = book.add(order(4, Side::Buy, 100, 2, 21));
  REQUIRE(second.events.size() == 1);
  expect_executed(second.events[0], 1, 4, 2, 100, 2, Side::Sell, 10);
  REQUIRE(!book.contains(1));
  REQUIRE(book.contains(2));
  REQUIRE(book.validate());
}

void price_priority_beats_time_and_side_symmetry() {
  Book book;
  book.add(order(1, Side::Sell, 101, 5, 1));
  book.add(order(2, Side::Sell, 100, 5, 2));
  auto buy = book.add(order(3, Side::Buy, 102, 7, 3));
  REQUIRE(buy.events.size() == 2);
  expect_executed(buy.events[0], 2, 3, 1, 100, 5, Side::Sell, 2);
  expect_executed(buy.events[1], 1, 3, 1, 101, 2, Side::Sell, 1);
  REQUIRE(book.contains(1));

  book.add(order(4, Side::Buy, 99, 5, 4));
  book.add(order(5, Side::Buy, 100, 5, 5));
  auto sell = book.add(order(6, Side::Sell, 98, 6, 6));
  REQUIRE(sell.events.size() == 2);
  expect_executed(sell.events[0], 5, 6, 1, 100, 5, Side::Buy, 5);
  expect_executed(sell.events[1], 4, 6, 1, 99, 1, Side::Buy, 4);
  REQUIRE(book.contains(4));
  REQUIRE(book.validate());
}

void time_priority_is_fifo_at_equal_price() {
  Book book;
  book.add(order(1, Side::Buy, 100, 5, 1));
  book.add(order(2, Side::Buy, 100, 5, 2));
  book.add(order(3, Side::Buy, 100, 5, 3));

  auto sell = book.add(order(4, Side::Sell, 100, 11, 4));
  REQUIRE(sell.events.size() == 3);
  expect_executed(sell.events[0], 1, 4, 1, 100, 5, Side::Buy, 1);
  expect_executed(sell.events[1], 2, 4, 1, 100, 5, Side::Buy, 2);
  expect_executed(sell.events[2], 3, 4, 1, 100, 1, Side::Buy, 3);
  REQUIRE(book.contains(3));
  REQUIRE(book.validate());
}

void cancel_head_middle_and_rejected_cancels() {
  Book book;
  book.add(order(1, Side::Sell, 100, 4, 10));
  book.add(order(2, Side::Sell, 100, 5, 10));
  book.add(order(3, Side::Sell, 100, 6, 10));

  auto wrong_owner = book.cancel(2, 99);
  REQUIRE(wrong_owner.status == Status::NotOwner);
  REQUIRE(wrong_owner.events.empty());
  REQUIRE(book.size() == 3);

  auto middle = book.cancel(2, 10);
  REQUIRE(middle.status == Status::Cancelled);
  expect_cancelled(middle.events.at(0), 2, 100, 5, Side::Sell, 10);

  auto head = book.cancel(1, 10);
  REQUIRE(head.status == Status::Cancelled);
  expect_cancelled(head.events.at(0), 1, 100, 4, Side::Sell, 10);

  auto fill = book.add(order(4, Side::Buy, 100, 1, 20));
  expect_executed(fill.events.at(0), 3, 4, 1, 100, 1, Side::Sell, 10);
  REQUIRE(book.contains(3));
  REQUIRE(book.validate());

  auto filled_cancel = book.add(order(5, Side::Buy, 100, 5, 20));
  REQUIRE(filled_cancel.events.size() == 1);
  expect_executed(filled_cancel.events[0], 3, 5, 2, 100, 5, Side::Sell, 10);
  REQUIRE(!book.contains(3));
  auto after_fill = book.cancel(3, 10);
  REQUIRE(after_fill.status == Status::NotFound);
  REQUIRE(book.validate());
}

void cancel_exposes_next_level() {
  Book book;
  book.add(order(1, Side::Buy, 101, 5, 1));
  book.add(order(2, Side::Buy, 100, 5, 1));
  REQUIRE(book.cancel(1, 1).status == Status::Cancelled);
  auto sell = book.add(order(3, Side::Sell, 100, 1, 2));
  REQUIRE(sell.events.size() == 1);
  expect_executed(sell.events[0], 2, 3, 1, 100, 1, Side::Buy, 1);
  REQUIRE(book.validate());
}

void duplicate_ids_and_reuse() {
  Book book;
  book.add(order(1, Side::Buy, 99, 5, 1));
  auto duplicate = book.add(order(1, Side::Sell, 101, 5, 2));
  REQUIRE(duplicate.status == Status::DuplicateId);
  REQUIRE(duplicate.events.empty());
  REQUIRE(book.size() == 1);
  REQUIRE(book.validate());

  REQUIRE(book.cancel(1, 1).status == Status::Cancelled);
  auto reused = book.add(order(1, Side::Sell, 101, 7, 2));
  REQUIRE(reused.status == Status::Ok);
  REQUIRE(reused.events.size() == 1);
  REQUIRE(book.validate());

  auto invalid = book.add(order(2, Side::Buy, 99, 0, 2));
  REQUIRE(invalid.status == Status::Invalid);
  REQUIRE(book.validate());
}

void instruments_are_isolated() {
  Exchange exchange;
  REQUIRE(exchange.add(1, "AAA", Side::Sell, 1, 100, 5).status == Status::Ok);
  REQUIRE(exchange.add(2, "BBB", Side::Buy, 1, 100, 5).status == Status::Ok);
  REQUIRE(exchange.instrument_count() == 2);
  REQUIRE(exchange.cancel(1, "AAA", 1).status == Status::Cancelled);
  REQUIRE(exchange.cancel(2, "BBB", 1).status == Status::Cancelled);
  REQUIRE(exchange.cancel(2, "MISSING", 1).status == Status::NotFound);
  REQUIRE(exchange.validate());
}

void concurrent_exchange_invariants() {
  Exchange exchange;
  constexpr int kThreads = 4;
  constexpr int kIterations = 1500;

  std::vector<std::thread> threads;
  std::atomic<bool> failed{false};
  for (int t = 0; t < kThreads; ++t) {
    threads.emplace_back([&, t] {
      const SessionId owner = static_cast<SessionId>(t + 1);
      for (int i = 0; i < kIterations; ++i) {
        const OrderId id =
            static_cast<OrderId>(t * kIterations + i + 1);
        const Side side = (i % 2 == 0) ? Side::Buy : Side::Sell;
        const Price price = static_cast<Price>(95 + (i % 11));
        const Quantity qty = static_cast<Quantity>(1 + (i % 7));
        auto added = exchange.add(owner, "HOT", side, id, price, qty);
        if (added.status != Status::Ok) {
          failed.store(true);
        }
        if (i % 3 == 0) {
          (void)exchange.cancel(owner, "HOT", id);
        }
        if (i % 4 == 0) {
          // Wrong-session cancellation must never remove the order.
          (void)exchange.cancel(owner + 100, "HOT", id);
        }
      }
    });
  }
  for (auto& thread : threads) {
    thread.join();
  }
  REQUIRE(!failed.load());
  REQUIRE(exchange.validate());
  REQUIRE(exchange.instrument_count() == 1);
}

void concurrent_instrument_creation() {
  Exchange exchange;
  constexpr int kThreads = 8;
  constexpr int kSymbols = 32;
  std::vector<std::thread> threads;
  for (int t = 0; t < kThreads; ++t) {
    threads.emplace_back([&, t] {
      const SessionId owner = static_cast<SessionId>(t + 1);
      for (int s = 0; s < kSymbols; ++s) {
        const std::string symbol = "SYM" + std::to_string(s);
        const OrderId id = static_cast<OrderId>(t * 100000 + s + 1);
        exchange.add(owner, symbol, Side::Buy, id, 100, 1);
      }
    });
  }
  for (auto& thread : threads) {
    thread.join();
  }
  REQUIRE(exchange.instrument_count() == kSymbols);
  REQUIRE(exchange.validate());
}

struct TestCase {
  const char* name;
  std::function<void()> function;
};

} // namespace

int main() {
  const std::vector<TestCase> tests = {
      {"empty_book", empty_book},
      {"non_crossing_orders_rest", non_crossing_orders_rest},
      {"exact_fill_uses_resting_price", exact_fill_uses_resting_price},
      {"incoming_partial_fill_rests_remainder",
       incoming_partial_fill_rests_remainder},
      {"resting_partial_fill_keeps_priority", resting_partial_fill_keeps_priority},
      {"price_priority_beats_time_and_side_symmetry",
       price_priority_beats_time_and_side_symmetry},
      {"time_priority_is_fifo_at_equal_price",
       time_priority_is_fifo_at_equal_price},
      {"cancel_head_middle_and_rejected_cancels",
       cancel_head_middle_and_rejected_cancels},
      {"cancel_exposes_next_level", cancel_exposes_next_level},
      {"duplicate_ids_and_reuse", duplicate_ids_and_reuse},
      {"instruments_are_isolated", instruments_are_isolated},
      {"concurrent_exchange_invariants", concurrent_exchange_invariants},
      {"concurrent_instrument_creation", concurrent_instrument_creation},
  };

  int failures = 0;
  for (const auto& test : tests) {
    try {
      test.function();
      std::cout << "PASS " << test.name << '\n';
    } catch (const std::exception& error) {
      ++failures;
      std::cerr << "FAIL " << test.name << ": " << error.what() << '\n';
    }
  }
  std::cout << (tests.size() - static_cast<std::size_t>(failures)) << "/"
            << tests.size() << " tests passed\n";
  return failures == 0 ? 0 : 1;
}
