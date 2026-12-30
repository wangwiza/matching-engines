#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

#include "matching/types.hpp"

namespace matching::protocol {

constexpr std::size_t kRequestSize = 32;
constexpr std::size_t kAckSize = 12;
constexpr std::uint8_t kVersion = 1;

struct Request {
  std::uint32_t sequence{};
  char type{};
  OrderId order_id{};
  Price price{};
  Quantity quantity{};
  std::string instrument;
};

struct DecodedRequest {
  bool header_ok{false};
  bool valid{false};
  std::uint32_t sequence{};
  Request request;
};

using RequestBytes = std::array<std::uint8_t, kRequestSize>;
using AckBytes = std::array<std::uint8_t, kAckSize>;

DecodedRequest decode_request(const RequestBytes& bytes);
AckBytes encode_ack(std::uint32_t sequence, Status status);

} // namespace matching::protocol
