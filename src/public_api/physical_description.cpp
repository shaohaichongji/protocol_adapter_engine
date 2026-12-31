#include "pae/compiler.h"

#include <limits>

#include "compiled_state_internal.h"

namespace pae {
namespace {

namespace plan = protocol_plan;
using public_api_internal::IsAsciiMessage;

// 【物理布局 01】长度和偏移来自协议规则；加法和收窄都必须先验证。
// 物理查询的算术边界用减法/检查加法，避免把溢出的范围错误解释为合法布局。
bool Fits(ByteRange range, std::size_t size) noexcept {
  return range.offset <= size && range.length <= size - range.offset;
}

bool AddChecked(std::size_t left, std::size_t right, std::size_t& output) noexcept {
  if (right > std::numeric_limits<std::size_t>::max() - left) return false;
  output = left + right;
  return true;
}

bool ToSize(std::uint64_t value, std::size_t& output) noexcept {
  if (value > std::numeric_limits<std::size_t>::max()) return false;
  output = static_cast<std::size_t>(value);
  return true;
}

bool RecordLengthBounds(const plan::MessageExecutionPlan& message,
                        ByteLengthBounds& output) noexcept {
  if (message.bounded_payload.has_value()) {
    const auto& bounded = *message.bounded_payload;
    std::size_t header = 0U;
    std::size_t trailer = 0U;
    std::size_t minimum_payload = 0U;
    std::size_t maximum_payload = 0U;
    std::size_t minimum_frame = 0U;
    std::size_t maximum_frame = 0U;
    std::size_t minimum_sum = 0U;
    std::size_t maximum_sum = 0U;
    return bounded.payload_field_index < message.fields.size() &&
           message.fields[bounded.payload_field_index].value_type == plan::ValueType::BYTES &&
           ToSize(bounded.header_length, header) && ToSize(bounded.trailer_length, trailer) &&
           ToSize(bounded.min_payload_length, minimum_payload) &&
           ToSize(bounded.max_payload_length, maximum_payload) &&
           ToSize(bounded.min_frame_length, minimum_frame) &&
           ToSize(bounded.max_frame_length, maximum_frame) && minimum_payload <= maximum_payload &&
           AddChecked(header, minimum_payload, minimum_sum) &&
           AddChecked(minimum_sum, trailer, minimum_sum) &&
           AddChecked(header, maximum_payload, maximum_sum) &&
           AddChecked(maximum_sum, trailer, maximum_sum) && minimum_sum == minimum_frame &&
           maximum_sum == maximum_frame && maximum_frame == message.frame_size &&
           (output = ByteLengthBounds{minimum_frame, maximum_frame}, true);
  }
  if (message.frame_size == 0U) return false;
  output = ByteLengthBounds{message.frame_size, message.frame_size};
  return true;
}

bool FrameSizeMatches(const plan::MessageExecutionPlan& message, std::size_t frame_size) noexcept {
  ByteLengthBounds bounds;
  if (!RecordLengthBounds(message, bounds) || frame_size < bounds.minimum ||
      frame_size > bounds.maximum) {
    return false;
  }
  if (message.bounded_payload.has_value()) {
    const auto& bounded = *message.bounded_payload;
    std::size_t header = 0U;
    std::size_t trailer = 0U;
    std::size_t minimum_payload = 0U;
    std::size_t maximum_payload = 0U;
    if (!ToSize(bounded.header_length, header) || !ToSize(bounded.trailer_length, trailer) ||
        !ToSize(bounded.min_payload_length, minimum_payload) ||
        !ToSize(bounded.max_payload_length, maximum_payload) || header > frame_size ||
        trailer > frame_size - header) {
      return false;
    }
    const std::size_t payload = frame_size - header - trailer;
    return payload >= minimum_payload && payload <= maximum_payload;
  }
  return frame_size == message.frame_size;
}

bool IntegrityWidth(const plan::FrozenIntegrityPlan& integrity, std::size_t& width) noexcept {
  if (integrity.algorithm == plan::IntegrityAlgorithm::SUM8) {
    width = 1U;
    return true;
  }
  if (integrity.algorithm == plan::IntegrityAlgorithm::CRC &&
      (integrity.crc_width == 8U || integrity.crc_width == 16U || integrity.crc_width == 32U ||
       integrity.crc_width == 64U)) {
    width = integrity.crc_width / 8U;
    return true;
  }
  return false;
}

// 解析校验存储位置，不计算 SUM8/CRC；可变尾部位置以调用方给定的帧长推导。
bool ResolveIntegrityStorage(const plan::MessageExecutionPlan& message, std::size_t frame_size,
                             std::optional<ByteRange>& output) noexcept {
  output.reset();
  if (!message.integrity.has_value()) return true;
  std::size_t width = 0U;
  std::size_t offset = 0U;
  if (!IntegrityWidth(*message.integrity, width) ||
      !ToSize(message.integrity->storage_offset, offset)) {
    return false;
  }
  if (message.integrity->storage_at_payload_end) {
    if (!message.bounded_payload.has_value()) return false;
    std::size_t trailer = 0U;
    if (!ToSize(message.bounded_payload->trailer_length, trailer) || width > trailer ||
        trailer > frame_size) {
      return false;
    }
    offset = frame_size - trailer;
  }
  const ByteRange range{offset, width};
  if (!Fits(range, frame_size)) return false;
  output = range;
  return true;
}

bool ResolveComputedLengthStorage(const plan::MessageExecutionPlan& message, std::size_t frame_size,
                                  std::optional<ByteRange>& output) noexcept {
  output.reset();
  if (!message.computed_length.has_value()) return true;
  std::size_t offset = 0U;
  std::size_t width = 0U;
  if (!ToSize(message.computed_length->storage_offset, offset) ||
      !ToSize(message.computed_length->storage_width, width) || width == 0U ||
      message.computed_length->field_index >= message.fields.size()) {
    return false;
  }
  const auto& field = message.fields[message.computed_length->field_index];
  if (field.offset != offset || field.width != width ||
      field.byte_order != message.computed_length->byte_order ||
      field.encode_source != plan::EncodeSource::COMPUTED) {
    return false;
  }
  const ByteRange range{offset, width};
  if (!Fits(range, frame_size)) return false;
  output = range;
  return true;
}

}  // namespace

// 【物理布局 02】先识别表示方式。文本消息没有固定的二进制字段偏移。
// 表示种类可查询 Binary/ASCII；后续物理布局仅支持 Binary，不读取帧或重复 Decode。
MessageRepresentationQueryResult CompiledProtocol::MessageRepresentation(
    std::size_t message_index) const noexcept {
  MessageRepresentationQueryResult result;
  if (!HasValue()) return result;
  const auto& plan_value = *impl_->state->Artifacts().Plan();
  if (message_index >= plan_value.Messages().size()) {
    result.status = PhysicalQueryStatus::INDEX_OUT_OF_RANGE;
    return result;
  }
  const auto& messages = plan_value.MessageExecutionPlans();
  if (message_index >= messages.size() || !Message(message_index).has_value()) {
    result.status = PhysicalQueryStatus::INTERNAL_CONTRACT_VIOLATION;
    return result;
  }
  result.status = PhysicalQueryStatus::OK;
  result.value = IsAsciiMessage(messages[message_index]) ? RecordRepresentation::ASCII_TEXT
                                                         : RecordRepresentation::BINARY;
  return result;
}

MessagePhysicalQueryResult CompiledProtocol::MessagePhysical(
    std::size_t message_index) const noexcept {
  MessagePhysicalQueryResult result;
  if (!HasValue()) return result;
  const auto& plan_value = *impl_->state->Artifacts().Plan();
  const auto& messages = plan_value.MessageExecutionPlans();
  if (message_index >= plan_value.Messages().size()) {
    result.status = PhysicalQueryStatus::INDEX_OUT_OF_RANGE;
    return result;
  }
  if (message_index >= messages.size() || !Message(message_index).has_value()) {
    result.status = PhysicalQueryStatus::INTERNAL_CONTRACT_VIOLATION;
    return result;
  }
  const auto& message = messages[message_index];
  if (IsAsciiMessage(message)) {
    result.status = PhysicalQueryStatus::REPRESENTATION_NOT_SUPPORTED;
    return result;
  }
  MessagePhysicalDescription output;
  output.message_index = message_index;
  std::optional<ByteRange> minimum_integrity_storage;
  if (!RecordLengthBounds(message, output.record_length) ||
      !ResolveIntegrityStorage(message, output.record_length.minimum, minimum_integrity_storage) ||
      !ResolveIntegrityStorage(message, output.record_length.maximum,
                               output.maximum_integrity_storage) ||
      !ResolveComputedLengthStorage(message, output.record_length.minimum,
                                    output.computed_length_storage)) {
    result.status = PhysicalQueryStatus::INTERNAL_CONTRACT_VIOLATION;
    return result;
  }
  output.integrity_storage_offset_depends_on_frame_size =
      message.integrity.has_value() && message.integrity->storage_at_payload_end;
  if (!output.integrity_storage_offset_depends_on_frame_size &&
      (minimum_integrity_storage.has_value() != output.maximum_integrity_storage.has_value() ||
       (minimum_integrity_storage.has_value() &&
        (minimum_integrity_storage->offset != output.maximum_integrity_storage->offset ||
         minimum_integrity_storage->length != output.maximum_integrity_storage->length)))) {
    result.status = PhysicalQueryStatus::INTERNAL_CONTRACT_VIOLATION;
    return result;
  }
  result.status = PhysicalQueryStatus::OK;
  result.value = output;
  return result;
}

// 【物理布局 03】变长消息需要以调用方提供的实际帧长解析末尾位置。
// frame_size 只用于校验合法长度与解析位置，不能替代对实际字节的 Matcher/完整性校验。
ResolvedMessagePhysicalQueryResult CompiledProtocol::ResolveMessagePhysical(
    std::size_t message_index, std::size_t frame_size) const noexcept {
  ResolvedMessagePhysicalQueryResult result;
  if (!HasValue()) return result;
  const auto& plan_value = *impl_->state->Artifacts().Plan();
  const auto& messages = plan_value.MessageExecutionPlans();
  if (message_index >= plan_value.Messages().size()) {
    result.status = PhysicalQueryStatus::INDEX_OUT_OF_RANGE;
    return result;
  }
  if (message_index >= messages.size() || !Message(message_index).has_value()) {
    result.status = PhysicalQueryStatus::INTERNAL_CONTRACT_VIOLATION;
    return result;
  }
  const auto& message = messages[message_index];
  if (IsAsciiMessage(message)) {
    result.status = PhysicalQueryStatus::REPRESENTATION_NOT_SUPPORTED;
    return result;
  }
  ByteLengthBounds bounds;
  if (!RecordLengthBounds(message, bounds)) {
    result.status = PhysicalQueryStatus::INTERNAL_CONTRACT_VIOLATION;
    return result;
  }
  if (!FrameSizeMatches(message, frame_size)) {
    result.status = PhysicalQueryStatus::FRAME_SIZE_MISMATCH;
    return result;
  }
  ResolvedMessagePhysicalDescription output;
  output.message_index = message_index;
  output.frame_size = frame_size;
  if (!ResolveIntegrityStorage(message, frame_size, output.integrity_storage) ||
      !ResolveComputedLengthStorage(message, frame_size, output.computed_length_storage)) {
    result.status = PhysicalQueryStatus::INTERNAL_CONTRACT_VIOLATION;
    return result;
  }
  result.status = PhysicalQueryStatus::OK;
  result.value = output;
  return result;
}

// 普通字段返回范围，位成员将数值掩码按容器字节序映射成物理字节掩码，不伪造整字节所有权。
FieldPhysicalQueryResult CompiledProtocol::FieldPhysical(std::size_t flat_index) const noexcept {
  FieldPhysicalQueryResult result;
  if (!HasValue()) return result;
  if (flat_index >= FieldCount()) {
    result.status = PhysicalQueryStatus::INDEX_OUT_OF_RANGE;
    return result;
  }
  const auto field_description = Field(flat_index);
  if (!field_description.has_value()) {
    result.status = PhysicalQueryStatus::INTERNAL_CONTRACT_VIOLATION;
    return result;
  }
  const auto& messages = impl_->state->Artifacts().Plan()->MessageExecutionPlans();
  if (field_description->message_index >= messages.size()) {
    result.status = PhysicalQueryStatus::INTERNAL_CONTRACT_VIOLATION;
    return result;
  }
  const auto& message = messages[field_description->message_index];
  if (IsAsciiMessage(message)) {
    result.status = PhysicalQueryStatus::REPRESENTATION_NOT_SUPPORTED;
    return result;
  }
  if (field_description->index_in_message >= message.fields.size()) {
    result.status = PhysicalQueryStatus::INTERNAL_CONTRACT_VIOLATION;
    return result;
  }
  ByteLengthBounds record_bounds;
  if (!RecordLengthBounds(message, record_bounds)) {
    result.status = PhysicalQueryStatus::INTERNAL_CONTRACT_VIOLATION;
    return result;
  }

  const auto& field = message.fields[field_description->index_in_message];
  FieldPhysicalDescription output;
  output.flat_field_index = flat_index;
  output.message_index = field_description->message_index;
  output.field_index = field_description->index_in_message;
  constexpr std::size_t kInvalidIndex = static_cast<std::size_t>(-1);
  if (field.bit_container_index == kInvalidIndex) {
    const ByteRange range{field.offset, field.width};
    bool bounded_payload = false;
    if (message.bounded_payload.has_value() &&
        message.bounded_payload->payload_field_index == output.field_index) {
      std::size_t header = 0U;
      std::size_t minimum_payload = 0U;
      std::size_t maximum_payload = 0U;
      if (!ToSize(message.bounded_payload->header_length, header) ||
          !ToSize(message.bounded_payload->min_payload_length, minimum_payload) ||
          !ToSize(message.bounded_payload->max_payload_length, maximum_payload) ||
          field.value_type != plan::ValueType::BYTES || range.offset != header ||
          range.length != maximum_payload) {
        result.status = PhysicalQueryStatus::INTERNAL_CONTRACT_VIOLATION;
        return result;
      }
      output.byte_value_length = ByteLengthBounds{minimum_payload, maximum_payload};
      output.byte_range_length_depends_on_frame_size = true;
      bounded_payload = true;
    }
    if (!Fits(range, bounded_payload ? record_bounds.maximum : record_bounds.minimum)) {
      result.status = PhysicalQueryStatus::INTERNAL_CONTRACT_VIOLATION;
      return result;
    }
    if (!bounded_payload && field.value_type == plan::ValueType::BYTES) {
      output.byte_value_length = ByteLengthBounds{field.width, field.width};
    }
    output.physical_kind = FieldPhysicalKind::BYTE_RANGE;
    output.maximum_byte_range = range;
  } else {
    if (field.bit_container_index >= message.bit_containers.size()) {
      result.status = PhysicalQueryStatus::INTERNAL_CONTRACT_VIOLATION;
      return result;
    }
    const auto& container = message.bit_containers[field.bit_container_index];
    const ByteRange container_range{container.offset, container.width};
    const bool byte_order_valid = container.width == 1U
                                      ? (container.byte_order == plan::ByteOrder::NOT_APPLICABLE ||
                                         container.byte_order == plan::ByteOrder::LITTLE ||
                                         container.byte_order == plan::ByteOrder::BIG)
                                      : (container.byte_order == plan::ByteOrder::LITTLE ||
                                         container.byte_order == plan::ByteOrder::BIG);
    if (container.width == 0U || container.width > kMaximumFieldPhysicalBitMasks ||
        !Fits(container_range, record_bounds.minimum) || field.bit_width == 0U ||
        field.bit_width > 64U || field.bit_shift >= 64U ||
        field.bit_width > 64U - field.bit_shift || !byte_order_valid) {
      result.status = PhysicalQueryStatus::INTERNAL_CONTRACT_VIOLATION;
      return result;
    }
    const std::uint64_t expected =
        field.bit_width == 64U ? std::numeric_limits<std::uint64_t>::max()
                               : ((std::uint64_t{1U} << field.bit_width) - 1U) << field.bit_shift;
    if (field.bit_mask != expected ||
        (container.width != 8U && (field.bit_mask >> (container.width * 8U)) != 0U)) {
      result.status = PhysicalQueryStatus::INTERNAL_CONTRACT_VIOLATION;
      return result;
    }
    output.physical_kind = FieldPhysicalKind::BIT_MASKS;
    for (std::size_t byte = 0U; byte < container.width; ++byte) {
      const std::size_t numeric_byte =
          container.byte_order == plan::ByteOrder::LITTLE ? byte : container.width - 1U - byte;
      const auto mask = static_cast<std::uint8_t>(field.bit_mask >> (numeric_byte * 8U));
      if (mask == 0U) continue;
      if (output.bit_mask_count >= output.bit_masks.size()) {
        result.status = PhysicalQueryStatus::INTERNAL_CONTRACT_VIOLATION;
        return result;
      }
      output.bit_masks[output.bit_mask_count++] = PhysicalBitMask{container.offset + byte, mask};
    }
    if (output.bit_mask_count == 0U) {
      result.status = PhysicalQueryStatus::INTERNAL_CONTRACT_VIOLATION;
      return result;
    }
  }
  result.status = PhysicalQueryStatus::OK;
  result.value = output;
  return result;
}

ResolvedFieldPhysicalQueryResult CompiledProtocol::ResolveFieldPhysical(
    std::size_t flat_index, std::size_t frame_size) const noexcept {
  ResolvedFieldPhysicalQueryResult result;
  const auto description = FieldPhysical(flat_index);
  if (description.status != PhysicalQueryStatus::OK || !description.value.has_value()) {
    result.status = description.status;
    return result;
  }
  const auto& source = *description.value;
  const auto& messages = impl_->state->Artifacts().Plan()->MessageExecutionPlans();
  if (source.message_index >= messages.size()) {
    result.status = PhysicalQueryStatus::INTERNAL_CONTRACT_VIOLATION;
    return result;
  }
  const auto& message = messages[source.message_index];
  if (!FrameSizeMatches(message, frame_size)) {
    result.status = PhysicalQueryStatus::FRAME_SIZE_MISMATCH;
    return result;
  }
  ResolvedFieldPhysicalDescription output;
  output.flat_field_index = source.flat_field_index;
  output.message_index = source.message_index;
  output.field_index = source.field_index;
  output.physical_kind = source.physical_kind;
  if (source.physical_kind == FieldPhysicalKind::BIT_MASKS) {
    output.bit_masks = source.bit_masks;
    output.bit_mask_count = source.bit_mask_count;
    for (std::size_t index = 0U; index < output.bit_mask_count; ++index) {
      if (output.bit_masks[index].frame_byte_index >= frame_size) {
        result.status = PhysicalQueryStatus::INTERNAL_CONTRACT_VIOLATION;
        return result;
      }
    }
  } else {
    if (!source.maximum_byte_range.has_value()) {
      result.status = PhysicalQueryStatus::INTERNAL_CONTRACT_VIOLATION;
      return result;
    }
    ByteRange range = *source.maximum_byte_range;
    if (source.byte_range_length_depends_on_frame_size) {
      if (!message.bounded_payload.has_value()) {
        result.status = PhysicalQueryStatus::INTERNAL_CONTRACT_VIOLATION;
        return result;
      }
      std::size_t header = 0U;
      std::size_t trailer = 0U;
      if (!ToSize(message.bounded_payload->header_length, header) ||
          !ToSize(message.bounded_payload->trailer_length, trailer) || header > frame_size ||
          trailer > frame_size - header || range.offset != header) {
        result.status = PhysicalQueryStatus::INTERNAL_CONTRACT_VIOLATION;
        return result;
      }
      range.length = frame_size - header - trailer;
    }
    if (!Fits(range, frame_size)) {
      result.status = PhysicalQueryStatus::INTERNAL_CONTRACT_VIOLATION;
      return result;
    }
    output.byte_range = range;
  }
  result.status = PhysicalQueryStatus::OK;
  result.value = output;
  return result;
}

}  // namespace pae
