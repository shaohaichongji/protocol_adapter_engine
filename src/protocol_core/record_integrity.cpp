#include "record_integrity_internal.h"

#include "record_bytes_internal.h"

namespace pae::protocol_core::codec_internal {

using protocol_plan::EncodeSource;
using protocol_plan::ValueType;

bool ResolvePayloadLength(const MessageExecutionPlan& message, std::size_t frame_size,
                          std::size_t& payload_length) noexcept {
  if (!message.bounded_payload.has_value()) {
    payload_length = 0U;
    return frame_size == message.frame_size;
  }
  const auto& bounded = *message.bounded_payload;
  if (bounded.header_length > frame_size ||
      bounded.trailer_length > frame_size - bounded.header_length) {
    return false;
  }
  payload_length = frame_size - static_cast<std::size_t>(bounded.header_length) -
                   static_cast<std::size_t>(bounded.trailer_length);
  return payload_length >= bounded.min_payload_length &&
         payload_length <= bounded.max_payload_length && frame_size >= bounded.min_frame_length &&
         frame_size <= bounded.max_frame_length;
}
bool ResolveIntegrity(const MessageExecutionPlan& message, std::size_t frame_size,
                      ResolvedIntegrity& resolved) noexcept {
  if (!message.integrity.has_value()) return true;
  const auto& integrity = *message.integrity;
  resolved.range_offset = static_cast<std::size_t>(integrity.range_offset);
  resolved.range_length = static_cast<std::size_t>(integrity.range_length);
  resolved.storage_offset = static_cast<std::size_t>(integrity.storage_offset);
  resolved.storage_width = 1U;
  if (integrity.algorithm == protocol_plan::IntegrityAlgorithm::CRC) {
    resolved.storage_width = static_cast<std::size_t>(integrity.crc_width / 8U);
  }
  if (message.bounded_payload.has_value()) {
    std::size_t payload_length = 0U;
    if (!ResolvePayloadLength(message, frame_size, payload_length) ||
        !integrity.storage_at_payload_end) {
      return false;
    }
    const std::size_t payload_end =
        static_cast<std::size_t>(message.bounded_payload->header_length) + payload_length;
    resolved.storage_offset = payload_end;
    if (integrity.range_ends_at_payload) {
      if (resolved.range_offset > payload_end) return false;
      resolved.range_length = payload_end - resolved.range_offset;
    }
  } else if (integrity.range_ends_at_payload || integrity.storage_at_payload_end) {
    return false;
  }
  return resolved.range_offset <= frame_size &&
         resolved.range_length <= frame_size - resolved.range_offset &&
         resolved.storage_offset <= frame_size &&
         resolved.storage_width <= frame_size - resolved.storage_offset &&
         !(resolved.storage_offset < resolved.range_offset + resolved.range_length &&
           resolved.range_offset < resolved.storage_offset + resolved.storage_width);
}

bool IntegrityDescriptorValid(const MessageExecutionPlan& message) noexcept {
  if (!message.integrity.has_value()) {
    return true;
  }
  const auto& integrity = *message.integrity;
  std::size_t storage_width = 1U;
  bool algorithm_valid = integrity.algorithm == protocol_plan::IntegrityAlgorithm::SUM8;
  if (integrity.algorithm == protocol_plan::IntegrityAlgorithm::CRC) {
    storage_width = static_cast<std::size_t>(integrity.crc_width / 8U);
    const std::uint32_t width_mask = integrity.crc_width == 16U ? 0xFFFFU : 0xFFFFFFFFU;
    algorithm_valid = (integrity.crc_width == 16U || integrity.crc_width == 32U) &&
                      integrity.crc_polynomial != 0U && (integrity.crc_polynomial & 1U) != 0U &&
                      (integrity.crc_polynomial & ~width_mask) == 0U &&
                      (integrity.crc_initial_value & ~width_mask) == 0U &&
                      (integrity.crc_xor_output & ~width_mask) == 0U &&
                      (integrity.storage_byte_order == ByteOrder::BIG ||
                       integrity.storage_byte_order == ByteOrder::LITTLE);
  }
  ResolvedIntegrity resolved;
  return algorithm_valid && ResolveIntegrity(message, message.frame_size, resolved) &&
         (message.bounded_payload.has_value() || resolved.range_length != 0U) &&
         resolved.storage_width == storage_width;
}

bool ComputedLengthDescriptorValid(const MessageExecutionPlan& message) noexcept {
  if (!message.computed_length.has_value()) {
    for (const FieldExecutionPlan& field : message.fields) {
      if (field.encode_source == EncodeSource::COMPUTED) return false;
    }
    return true;
  }
  const FrozenComputedLengthPlan& computed = *message.computed_length;
  if (computed.field_index >= message.fields.size()) return false;
  const FieldExecutionPlan& field = message.fields[computed.field_index];
  const bool width_valid =
      computed.storage_width == 1U || computed.storage_width == 2U || computed.storage_width == 4U;
  const bool order_valid =
      computed.storage_width == 1U
          ? computed.byte_order == ByteOrder::NOT_APPLICABLE
          : (computed.byte_order == ByteOrder::BIG || computed.byte_order == ByteOrder::LITTLE);
  const bool frame_scope = computed.scope == ComputedLengthScope::FRAME;
  const bool region_scope = computed.scope == ComputedLengthScope::REGION;
  const bool payload_scope = computed.scope == ComputedLengthScope::PAYLOAD;
  const std::size_t storage_limit =
      message.bounded_payload.has_value()
          ? static_cast<std::size_t>(message.bounded_payload->header_length)
          : message.frame_size;
  const std::size_t expected =
      payload_scope && message.bounded_payload.has_value()
          ? static_cast<std::size_t>(message.bounded_payload->max_payload_length)
          : (frame_scope ? message.frame_size : computed.range_length);
  return width_valid && order_valid && computed.storage_offset <= storage_limit &&
         computed.storage_width <= storage_limit - computed.storage_offset &&
         (frame_scope || region_scope || payload_scope) &&
         (!frame_scope || (computed.range_offset == 0U && computed.range_length == 0U)) &&
         (!region_scope ||
          (computed.range_length != 0U && computed.range_offset <= message.frame_size &&
           computed.range_length <= message.frame_size - computed.range_offset)) &&
         (!payload_scope || (message.bounded_payload.has_value() && computed.range_offset == 0U &&
                             computed.range_length == 0U)) &&
         computed.expected_value == expected &&
         FitsUnsignedWidth(expected, computed.storage_width) &&
         field.value_type == ValueType::UINT64 && field.encode_source == EncodeSource::COMPUTED &&
         field.offset == computed.storage_offset && field.width == computed.storage_width &&
         field.byte_order == computed.byte_order && !field.has_constant &&
         field.bit_container_index == kInvalidIndex;
}

bool ComputedLengthMatches(const MessageExecutionPlan& message, const std::uint8_t* data,
                           std::size_t frame_size,
                           std::uint64_t& actual PAE_OPERATION_COUNTS_PARAMETER) noexcept {
  if (!message.computed_length.has_value()) return true;
  const FrozenComputedLengthPlan& computed = *message.computed_length;
  PAE_INCREMENT_OPERATION_COUNT(computed_length_fields_verified);
  std::size_t expected = computed.expected_value;
  if (message.bounded_payload.has_value()) {
    std::size_t payload_length = 0U;
    if (!ResolvePayloadLength(message, frame_size, payload_length)) return false;
    if (computed.scope == ComputedLengthScope::FRAME) expected = frame_size;
    if (computed.scope == ComputedLengthScope::PAYLOAD) expected = payload_length;
  }
  return LoadUnsigned(data + computed.storage_offset, computed.storage_width, computed.byte_order,
                      actual) &&
         actual == expected;
}

std::uint8_t Sum8(const std::uint8_t* data, std::size_t offset, std::size_t length,
                  bool review PAE_OPERATION_COUNTS_PARAMETER) noexcept {
  std::uint8_t sum = 0U;
  for (std::size_t index = 0U; index < length; ++index) {
#if defined(PAE_ENABLE_OPERATION_COUNTERS)
    if (review) {
      ++counts.integrity_bytes_verified;
    } else {
      ++counts.integrity_bytes_accumulated;
    }
#else
    static_cast<void>(review);
#endif
    sum = static_cast<std::uint8_t>(sum + data[offset + index]);
  }
  return sum;
}
namespace {
std::uint32_t ReverseLowBits(std::uint32_t value, std::uint8_t width) noexcept {
  std::uint32_t reversed = 0U;
  for (std::uint8_t index = 0U; index < width; ++index) {
    reversed = static_cast<std::uint32_t>((reversed << 1U) | (value & 1U));
    value >>= 1U;
  }
  return reversed;
}
}  // namespace

std::uint32_t Crc(const FrozenIntegrityPlan& integrity, const std::uint8_t* data,
                  std::size_t range_offset, std::size_t range_length,
                  bool review PAE_OPERATION_COUNTS_PARAMETER) noexcept {
  const std::uint32_t mask = integrity.crc_width == 16U ? 0xFFFFU : 0xFFFFFFFFU;
  const std::uint32_t top_bit = std::uint32_t{1U} << (integrity.crc_width - 1U);
  std::uint32_t value = integrity.crc_initial_value;
  for (std::size_t index = 0U; index < range_length; ++index) {
#if defined(PAE_ENABLE_OPERATION_COUNTERS)
    if (review) {
      ++counts.integrity_bytes_verified;
    } else {
      ++counts.integrity_bytes_accumulated;
    }
#else
    static_cast<void>(review);
#endif
    std::uint32_t input = data[range_offset + index];
    if (integrity.crc_reflect_input) {
      input = ReverseLowBits(input, 8U);
    }
    value ^= input << (integrity.crc_width - 8U);
    for (std::uint8_t bit = 0U; bit < 8U; ++bit) {
      const bool high = (value & top_bit) != 0U;
      value = static_cast<std::uint32_t>((value << 1U) & mask);
      if (high) {
        value ^= integrity.crc_polynomial;
      }
    }
  }
  if (integrity.crc_reflect_output) {
    value = ReverseLowBits(value, integrity.crc_width);
  }
  return static_cast<std::uint32_t>((value ^ integrity.crc_xor_output) & mask);
}

bool IntegrityMatches(const MessageExecutionPlan& message, const std::uint8_t* data,
                      std::size_t frame_size PAE_OPERATION_COUNTS_PARAMETER) noexcept {
  if (!IntegrityDescriptorValid(message)) {
    return false;
  }
  if (!message.integrity.has_value()) {
    return true;
  }
  const auto& integrity = *message.integrity;
  ResolvedIntegrity resolved;
  if (!ResolveIntegrity(message, frame_size, resolved)) return false;
  if (integrity.algorithm == protocol_plan::IntegrityAlgorithm::SUM8) {
    return Sum8(data, resolved.range_offset, resolved.range_length,
                true PAE_OPERATION_COUNTS_ARGUMENT) == data[resolved.storage_offset];
  }
  std::uint64_t stored = 0U;
  return LoadUnsigned(data + resolved.storage_offset, resolved.storage_width,
                      integrity.storage_byte_order, stored) &&
         Crc(integrity, data, resolved.range_offset, resolved.range_length,
             true PAE_OPERATION_COUNTS_ARGUMENT) == stored;
}


}  // namespace pae::protocol_core::codec_internal
