#include "matching/protocol.hpp"

#include <cstring>

namespace matching::protocol {
namespace {

constexpr std::uint8_t kRequestMagic[4] = {'M', 'E', 'N', 'G'};
constexpr std::uint8_t kAckMagic[4] = {'M', 'A', 'C', 'K'};

std::uint16_t read_u16(const RequestBytes& bytes, std::size_t offset) {
  return static_cast<std::uint16_t>(bytes[offset]) |
         static_cast<std::uint16_t>(bytes[offset + 1]) << 8;
}

std::uint32_t read_u32(const RequestBytes& bytes, std::size_t offset) {
  return static_cast<std::uint32_t>(bytes[offset]) |
         (static_cast<std::uint32_t>(bytes[offset + 1]) << 8) |
         (static_cast<std::uint32_t>(bytes[offset + 2]) << 16) |
         (static_cast<std::uint32_t>(bytes[offset + 3]) << 24);
}

void write_u32(AckBytes& bytes, std::size_t offset, std::uint32_t value) {
  bytes[offset] = static_cast<std::uint8_t>(value & 0xffU);
  bytes[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xffU);
  bytes[offset + 2] = static_cast<std::uint8_t>((value >> 16) & 0xffU);
  bytes[offset + 3] = static_cast<std::uint8_t>((value >> 24) & 0xffU);
}

bool decode_instrument(const RequestBytes& bytes, std::string& instrument) {
  std::size_t length = 0;
  bool saw_nul = false;
  for (std::size_t i = 24; i < 32; ++i) {
    const std::uint8_t byte = bytes[i];
    if (byte == 0) {
      saw_nul = true;
      continue;
    }
    if (saw_nul) {
      return false;
    }
    if (byte < 0x21 || byte > 0x7e) {
      return false;
    }
    ++length;
  }
  if (length == 0) {
    return false;
  }
  instrument.assign(reinterpret_cast<const char*>(bytes.data() + 24), length);
  return true;
}

} // namespace

DecodedRequest decode_request(const RequestBytes& bytes) {
  DecodedRequest decoded;
  decoded.header_ok =
      std::memcmp(bytes.data(), kRequestMagic, sizeof(kRequestMagic)) == 0 &&
      bytes[4] == kVersion;
  if (!decoded.header_ok) {
    return decoded;
  }

  decoded.sequence = read_u32(bytes, 8);
  decoded.request.sequence = decoded.sequence;
  decoded.request.type = static_cast<char>(bytes[5]);
  decoded.request.order_id = read_u32(bytes, 12);
  decoded.request.price = read_u32(bytes, 16);
  decoded.request.quantity = read_u32(bytes, 20);

  const bool reserved_zero = read_u16(bytes, 6) == 0;
  const bool instrument_ok = decode_instrument(bytes, decoded.request.instrument);
  const bool type_ok = decoded.request.type == 'B' ||
                       decoded.request.type == 'S' ||
                       decoded.request.type == 'C';
  const bool fields_ok =
      decoded.request.type == 'C'
          ? decoded.request.price == 0 && decoded.request.quantity == 0
          : decoded.request.type == 'B' || decoded.request.type == 'S'
                ? decoded.request.quantity > 0
                : false;

  decoded.valid = reserved_zero && instrument_ok && type_ok && fields_ok;
  return decoded;
}

AckBytes encode_ack(std::uint32_t sequence, Status status) {
  AckBytes bytes{};
  std::memcpy(bytes.data(), kAckMagic, sizeof(kAckMagic));
  bytes[4] = kVersion;
  bytes[5] = static_cast<std::uint8_t>(status);
  write_u32(bytes, 8, sequence);
  return bytes;
}

} // namespace matching::protocol
