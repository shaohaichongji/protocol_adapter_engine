#pragma once

#include "complete_record_codec.h"

#include <limits>

namespace pae::protocol_core::codec_internal {

using protocol_plan::ByteOrder;
using protocol_plan::FieldExecutionPlan;

struct AddressRange {
  std::uintptr_t begin = 0U;
  std::uintptr_t end = 0U;
};
constexpr std::size_t kPresenceWordBits = 64U;

inline std::size_t PresenceWordCount(std::size_t bit_count) noexcept {
  return bit_count / kPresenceWordBits + (bit_count % kPresenceWordBits == 0U ? 0U : 1U);
}

inline bool GetAddressRange(const void* data, std::size_t size, AddressRange& range) noexcept {
  if (size == 0U) {
    range = AddressRange{};
    return true;
  }
  if (data == nullptr) {
    return false;
  }
  const auto begin = reinterpret_cast<std::uintptr_t>(data);
  if (size > std::numeric_limits<std::uintptr_t>::max() - begin) {
    return false;
  }
  range.begin = begin;
  range.end = begin + size;
  return true;
}

inline bool GetArrayAddressRange(const void* data, std::size_t count, std::size_t element_size,
                          AddressRange& range) noexcept {
  if (element_size != 0U && count > std::numeric_limits<std::size_t>::max() / element_size) {
    return false;
  }
  return GetAddressRange(data, count * element_size, range);
}

inline bool RangesOverlap(const AddressRange& left, const AddressRange& right) noexcept {
  if (left.begin == left.end || right.begin == right.end) {
    return false;
  }
  return left.begin < right.end && right.begin < left.end;
}

inline bool FitsUnsignedWidth(std::uint64_t value, std::size_t byte_width) noexcept {
  if (byte_width == 0U || byte_width > 8U) {
    return false;
  }
  if (byte_width == 8U) {
    return true;
  }
  const auto bit_count = static_cast<unsigned>(byte_width * 8U);
  return value < (std::uint64_t{1U} << bit_count);
}

inline bool FitsUnsignedBits(std::uint64_t value, std::size_t bit_width) noexcept {
  return bit_width == 64U || (bit_width != 0U && bit_width < 64U &&
                              value < (std::uint64_t{1U} << static_cast<unsigned>(bit_width)));
}

inline bool FitsSignedWidth(std::int64_t value, std::size_t byte_width) noexcept {
  if (byte_width == 0U || byte_width > 8U) {
    return false;
  }
  if (byte_width == 8U) {
    return true;
  }
  const unsigned magnitude_bits = static_cast<unsigned>(byte_width * 8U - 1U);
  const std::int64_t minimum = -static_cast<std::int64_t>(std::uint64_t{1U} << magnitude_bits);
  const std::int64_t maximum =
      static_cast<std::int64_t>((std::uint64_t{1U} << magnitude_bits) - 1U);
  return value >= minimum && value <= maximum;
}

inline bool InterpretSigned(std::uint64_t raw, std::size_t byte_width, std::int64_t& value) noexcept {
  if (byte_width == 0U || byte_width > 8U) {
    return false;
  }
  const unsigned bits = static_cast<unsigned>(byte_width * 8U);
  const std::uint64_t sign = std::uint64_t{1U} << (bits - 1U);
  if ((raw & sign) == 0U) {
    value = static_cast<std::int64_t>(raw);
    return true;
  }
  const std::uint64_t mask =
      bits == 64U ? (std::numeric_limits<std::uint64_t>::max)() : (std::uint64_t{1U} << bits) - 1U;
  const std::uint64_t magnitude = ((~raw) & mask) + 1U;
  if (magnitude == (std::uint64_t{1U} << 63U)) {
    value = (std::numeric_limits<std::int64_t>::min)();
  } else {
    value = -static_cast<std::int64_t>(magnitude);
  }
  return true;
}

inline std::uint64_t ExtractBitfield(std::uint64_t container, const FieldExecutionPlan& field) noexcept {
  return (container & field.bit_mask) >> field.bit_shift;
}

inline bool IsIntegerByteOrderValid(ByteOrder order, std::size_t byte_width) noexcept {
  if (byte_width == 1U) {
    return order == ByteOrder::NOT_APPLICABLE || order == ByteOrder::BIG ||
           order == ByteOrder::LITTLE;
  }
  return order == ByteOrder::BIG || order == ByteOrder::LITTLE;
}

inline bool LoadUnsigned(const std::uint8_t* data, std::size_t byte_width, ByteOrder order,
                  std::uint64_t& value) noexcept {
  if (data == nullptr || byte_width == 0U || byte_width > 8U ||
      !IsIntegerByteOrderValid(order, byte_width)) {
    return false;
  }
  value = 0U;
  if (byte_width == 1U || order == ByteOrder::BIG) {
    for (std::size_t index = 0U; index < byte_width; ++index) {
      value = (value << 8U) | data[index];
    }
    return true;
  }
  for (std::size_t index = 0U; index < byte_width; ++index) {
    const auto shift = static_cast<unsigned>(index * 8U);
    value |= std::uint64_t{data[index]} << shift;
  }
  return true;
}

inline bool StoreUnsigned(std::uint64_t value, std::uint8_t* data, std::size_t byte_width,
                   ByteOrder order) noexcept {
  if (data == nullptr || !IsIntegerByteOrderValid(order, byte_width) ||
      !FitsUnsignedWidth(value, byte_width)) {
    return false;
  }
  for (std::size_t index = 0U; index < byte_width; ++index) {
    const std::size_t source_index = order == ByteOrder::BIG ? byte_width - 1U - index : index;
    const auto shift = static_cast<unsigned>(source_index * 8U);
    data[index] = static_cast<std::uint8_t>((value >> shift) & 0xFFU);
  }
  return true;
}
inline bool IsAllowedAscii(const FieldExecutionPlan& field, std::uint8_t character) noexcept {
  if (character > 0x7FU) return false;
  const std::uint64_t word = character < 64U ? field.allowed_ascii_low : field.allowed_ascii_high;
  return (word & (std::uint64_t{1U} << (character % 64U))) != 0U;
}
}  // namespace pae::protocol_core::codec_internal
