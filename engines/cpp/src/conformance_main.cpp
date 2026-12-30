#include <cstdint>
#include <iostream>
#include <sstream>
#include <string>

#include "matching/exchange.hpp"

namespace {

const char* side_name(matching::Side side) {
  return side == matching::Side::Buy ? "BUY" : "SELL";
}

void print_result(const std::string& symbol, const matching::CommandResult& result) {
  std::cout << "STATUS " << matching::status_name(result.status) << '\n';
  for (const auto& event : result.events) {
    switch (event.type) {
    case matching::EventType::Added:
      std::cout << "EVENT ADDED " << symbol << ' ' << event.order_id << ' '
                << event.price << ' ' << event.quantity << ' '
                << side_name(event.side) << ' ' << event.owner << '\n';
      break;
    case matching::EventType::Executed:
      std::cout << "EVENT EXECUTED " << symbol << ' ' << event.order_id << ' '
                << event.incoming_id << ' ' << event.execution_id << ' '
                << event.price << ' ' << event.quantity << ' '
                << side_name(event.side) << ' ' << event.owner << '\n';
      break;
    case matching::EventType::Cancelled:
      std::cout << "EVENT CANCELLED " << symbol << ' ' << event.order_id << ' '
                << event.price << ' ' << event.quantity << ' '
                << side_name(event.side) << ' ' << event.owner << '\n';
      break;
    }
  }
}

} // namespace

int main() {
  matching::Exchange exchange;
  std::string line;
  std::size_t line_number = 0;
  while (std::getline(std::cin, line)) {
    ++line_number;
    std::istringstream input(line);
    std::string command;
    if (!(input >> command) || command[0] == '#') {
      continue;
    }

    matching::SessionId session = 0;
    matching::OrderId id = 0;
    std::string symbol;
    matching::CommandResult result;

    if (command == "N") {
      char side = 0;
      matching::Price price = 0;
      matching::Quantity quantity = 0;
      if (!(input >> session >> id >> side >> price >> quantity >> symbol) ||
          (side != 'B' && side != 'S')) {
        std::cerr << "invalid command on line " << line_number << '\n';
        return 1;
      }
      result = exchange.add(session, symbol, side == 'B' ? matching::Side::Buy
                                                         : matching::Side::Sell,
                            id, price, quantity);
    } else if (command == "C") {
      if (!(input >> session >> id >> symbol)) {
        std::cerr << "invalid command on line " << line_number << '\n';
        return 1;
      }
      result = exchange.cancel(session, symbol, id);
    } else {
      std::cerr << "unknown command on line " << line_number << '\n';
      return 1;
    }
    print_result(symbol, result);
  }
  return 0;
}
