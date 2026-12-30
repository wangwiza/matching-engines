#pragma once

#include <cstdint>
#include <vector>

namespace matching {

using OrderId = std::uint32_t;
using Price = std::uint32_t;
using Quantity = std::uint32_t;
using SessionId = std::uint64_t;
using ExecutionId = std::uint32_t;

enum class Side : std::uint8_t { Buy, Sell };

enum class Status : std::uint8_t {
  Ok = 0,
  Cancelled = 1,
  NotFound = 2,
  NotOwner = 3,
  DuplicateId = 4,
  Invalid = 5,
};

enum class EventType : std::uint8_t { Added, Executed, Cancelled };

struct Event {
  EventType type{};
  OrderId order_id{};
  OrderId incoming_id{};
  ExecutionId execution_id{};
  Price price{};
  Quantity quantity{};
  Side side{};
  SessionId owner{};
};

struct CommandResult {
  Status status{Status::Ok};
  std::vector<Event> events;
};

inline const char* status_name(Status status) {
  switch (status) {
  case Status::Ok:
    return "OK";
  case Status::Cancelled:
    return "CANCELLED";
  case Status::NotFound:
    return "NOT_FOUND";
  case Status::NotOwner:
    return "NOT_OWNER";
  case Status::DuplicateId:
    return "DUPLICATE_ID";
  case Status::Invalid:
    return "INVALID";
  }
  return "UNKNOWN";
}

} // namespace matching
