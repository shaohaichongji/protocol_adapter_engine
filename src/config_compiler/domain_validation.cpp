#include "validation_pipeline_internal.h"
#include "compiler_diagnostic_internal.h"
#include "budget_internal.h"
#include "../protocol_plan/decimal_conversion_internal.h"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <utility>
#include <unordered_map>
#include <unordered_set>

namespace pae::config_compiler {

using namespace compiler_internal;

namespace {

template <typename Item, typename OriginAccessor>
bool BuildUniqueIdIndex(const std::vector<Item>& items,
                        std::unordered_map<std::string, std::size_t>& index,
                        OriginAccessor origin_accessor, CompileDiagnostic& diagnostic) {
  index.clear();
  index.reserve(items.size());
  for (std::size_t item_index = 0U; item_index < items.size(); ++item_index) {
    const auto [unused, inserted] = index.emplace(items[item_index].id, item_index);
    static_cast<void>(unused);
    if (!inserted) {
      return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION, CompileError::DUPLICATE_ID,
                           ChildPointer(origin_accessor(items[item_index]), "id"),
                           "stable ID is duplicated in its scope");
    }
  }
  return true;
}

std::pair<std::uint64_t, std::uint64_t> MessageFrameBounds(const MessageIr& message) noexcept {
  if (message.bounded_payload.has_value()) {
    return {message.bounded_payload->min_frame_length, message.bounded_payload->max_frame_length};
  }
  return {message.frame_length_bytes, message.frame_length_bytes};
}

bool MessageHasSyncMatcher(const MessageIr& message,
                           const std::vector<std::uint8_t>& sync) noexcept {
  for (std::size_t offset = 0U; offset < sync.size(); ++offset) {
    bool matched = false;
    for (const MatcherClauseIr& matcher : message.matcher_clauses) {
      if (matcher.kind != MatcherKind::FIXED_BYTES || offset < matcher.byte_offset ||
          offset - matcher.byte_offset >= matcher.bytes.size()) {
        continue;
      }
      matched = matcher.bytes[offset - matcher.byte_offset] == sync[offset];
      break;
    }
    if (!matched) {
      return false;
    }
  }
  return true;
}

bool MessageHasLengthField(const MessageIr& message, const FramingProfileIr& framing) noexcept {
  for (const FieldIr& field : message.fields) {
    if (field.value_type == ValueType::UINT64 && field.computed_length.has_value() &&
        field.computed_length->scope == ComputedLengthScope::FRAME &&
        field.wire.codec == WireCodec::UNSIGNED_INTEGER &&
        field.wire.byte_offset == framing.length_field_offset &&
        field.wire.byte_width == framing.length_field_width &&
        field.wire.byte_order == framing.length_field_byte_order) {
      return true;
    }
  }
  return false;
}

bool ValidateStreamFramingLocal(const FramingProfileIr& framing, CompileDiagnostic& diagnostic) {
  if (framing.input_kind == InputKind::COMPLETE_RECORD) {
    return framing.strategy == FramingStrategy::COMPLETE_RECORD;
  }
  if (framing.strategy == FramingStrategy::FIXED_LENGTH) {
    if (framing.frame_length_bytes == 0U) {
      return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                           CompileError::INTEGER_OUT_OF_RANGE,
                           ChildPointer(framing.origin.json_pointer, "frame_length_bytes"),
                           "fixed stream frame length must be greater than zero");
    }
    return true;
  }
  if (framing.strategy == FramingStrategy::SYNC_FIXED_LENGTH) {
    if (framing.frame_length_bytes == 0U || framing.sync_bytes.empty() ||
        framing.sync_bytes.size() > framing.frame_length_bytes) {
      return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                           CompileError::FIELD_OUT_OF_BOUNDS, framing.origin.json_pointer,
                           "sync header must fit inside the fixed stream frame");
    }
    return true;
  }
  if (framing.strategy == FramingStrategy::ASCII_CRLF) {
    if (framing.sync_bytes != std::vector<std::uint8_t>{0x0DU, 0x0AU} ||
        framing.frame_length_bytes != 0U || framing.length_field_offset != 0U ||
        framing.length_field_width != 0U ||
        framing.length_field_byte_order != ByteOrder::NOT_APPLICABLE ||
        framing.minimum_frame_length != 0U || framing.maximum_frame_length < 2U) {
      return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                           CompileError::ASCII_STREAM_PROFILE_MISMATCH, framing.origin.json_pointer,
                           "ASCII CRLF framing profile members are inconsistent");
    }
    return true;
  }
  if (framing.strategy != FramingStrategy::SYNC_LENGTH_FIELD || framing.sync_bytes.empty() ||
      (framing.length_field_width != 1U && framing.length_field_width != 2U &&
       framing.length_field_width != 4U) ||
      (framing.length_field_width == 1U &&
       framing.length_field_byte_order != ByteOrder::NOT_APPLICABLE) ||
      (framing.length_field_width != 1U && framing.length_field_byte_order != ByteOrder::BIG &&
       framing.length_field_byte_order != ByteOrder::LITTLE) ||
      framing.minimum_frame_length == 0U ||
      framing.minimum_frame_length > framing.maximum_frame_length ||
      framing.length_field_offset >
          (std::numeric_limits<std::uint64_t>::max)() - framing.length_field_width ||
      framing.length_field_offset + framing.length_field_width > framing.minimum_frame_length) {
    return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                         CompileError::FIELD_OUT_OF_BOUNDS, framing.origin.json_pointer,
                         "stream length field and frame bounds are inconsistent");
  }
  const std::uint64_t length_end = framing.length_field_offset + framing.length_field_width;
  if (framing.length_field_offset < framing.sync_bytes.size() && length_end > 0U) {
    return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION, CompileError::FIELD_OVERLAP,
                         ChildPointer(framing.origin.json_pointer, "length_field"),
                         "stream length field overlaps the offset-zero sync header");
  }
  const std::uint64_t representable =
      framing.length_field_width == 1U
          ? 0xFFU
          : (framing.length_field_width == 2U ? 0xFFFFU : 0xFFFFFFFFULL);
  if (framing.maximum_frame_length > representable) {
    return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                         CompileError::VALUE_NOT_REPRESENTABLE,
                         ChildPointer(framing.origin.json_pointer, "maximum_frame_length"),
                         "maximum stream frame length does not fit the length field");
  }
  return true;
}

bool FitsUnsignedWidth(std::uint64_t value, std::uint64_t byte_width) noexcept {
  if (byte_width >= 8U) {
    return true;
  }
  const unsigned bit_count = static_cast<unsigned>(byte_width * 8U);
  return value < (std::uint64_t{1U} << bit_count);
}

bool FitsUnsignedBits(std::uint64_t value, std::uint64_t bit_width) noexcept {
  return bit_width == 64U || (bit_width != 0U && bit_width < 64U &&
                              value < (std::uint64_t{1U} << static_cast<unsigned>(bit_width)));
}

bool FitsSignedWidth(std::int64_t value, std::uint64_t byte_width) noexcept {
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

std::uint8_t EncodeUnsignedConstantByte(std::uint64_t value, std::uint64_t byte_width,
                                        ByteOrder byte_order, std::uint64_t byte_index) noexcept {
  const std::uint64_t encoded_index =
      byte_order == ByteOrder::BIG ? byte_width - 1U - byte_index : byte_index;
  const unsigned shift = static_cast<unsigned>(encoded_index * 8U);
  return static_cast<std::uint8_t>((value >> shift) & 0xFFU);
}

std::uint64_t BitWidthMask(std::uint64_t byte_width) noexcept {
  return byte_width == 8U ? (std::numeric_limits<std::uint64_t>::max)()
                          : (std::uint64_t{1U} << static_cast<unsigned>(byte_width * 8U)) - 1U;
}

bool FixedMatchersCanIntersect(const MessageIr& left, const MessageIr& right) {
  if (left.ascii_text.has_value() || right.ascii_text.has_value()) {
    return false;
  }
  const std::uint64_t left_min =
      left.bounded_payload.has_value() ? left.bounded_payload->min_frame_length :
                                       left.frame_length_bytes;
  const std::uint64_t left_max = left.frame_length_bytes;
  const std::uint64_t right_min =
      right.bounded_payload.has_value() ? right.bounded_payload->min_frame_length :
                                        right.frame_length_bytes;
  const std::uint64_t right_max = right.frame_length_bytes;
  if (left_max < right_min || right_max < left_min) {
    return false;
  }
  std::unordered_map<std::uint64_t, std::uint8_t> left_bytes;
  for (const MatcherClauseIr& matcher : left.matcher_clauses) {
    if (matcher.kind != MatcherKind::FIXED_BYTES) {
      continue;
    }
    for (std::size_t index = 0U; index < matcher.bytes.size(); ++index) {
      left_bytes.emplace(matcher.byte_offset + index, matcher.bytes[index]);
    }
  }
  for (const MatcherClauseIr& matcher : right.matcher_clauses) {
    if (matcher.kind != MatcherKind::FIXED_BYTES) {
      continue;
    }
    for (std::size_t index = 0U; index < matcher.bytes.size(); ++index) {
      const auto left_byte = left_bytes.find(matcher.byte_offset + index);
      if (left_byte != left_bytes.end() && left_byte->second != matcher.bytes[index]) {
        return false;
      }
    }
  }
  return true;
}

bool AddUint64Checked(std::uint64_t value, std::uint64_t& total) noexcept {
  if (value > (std::numeric_limits<std::uint64_t>::max)() - total) return false;
  total += value;
  return true;
}

// 解析本消息字段引用并推导记录长度；变长字段的后继 literal 用于明确文本边界。
bool ValidateTextAction(TextActionIr& action,
                        const std::unordered_map<std::string, std::size_t>& ids,
                        const std::vector<FieldIr>& fields, std::vector<bool>& referenced,
                        ResourceRequirements& requirements, CompileDiagnostic& diagnostic) {
  std::vector<bool> local_references(fields.size(), false);
  std::uint64_t minimum = 0U;
  std::uint64_t maximum = 0U;
  for (std::size_t index = 0U; index < action.segments.size(); ++index) {
    TextSegmentIr& segment = action.segments[index];
    if (segment.kind == TextSegmentKind::LITERAL) {
      if (segment.literal.empty() || !AddUint64Checked(segment.literal.size(), minimum) ||
          !AddUint64Checked(segment.literal.size(), maximum)) {
        return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                             CompileError::ASCII_LITERAL_INVALID, segment.origin.json_pointer,
                             "text literal is empty or record length arithmetic overflows");
      }
      continue;
    }
    const auto field = ids.find(segment.field_id);
    if (field == ids.end()) {
      return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                           CompileError::UNKNOWN_REFERENCE,
                           ChildPointer(segment.origin.json_pointer, "field_id"),
                           "text segment references an unknown field");
    }
    segment.field_index = field->second;
    if (local_references[field->second]) {
      return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                           CompileError::DUPLICATE_REFERENCE,
                           ChildPointer(segment.origin.json_pointer, "field_id"),
                           "a field may appear at most once in each text action");
    }
    local_references[field->second] = true;
    referenced[field->second] = true;
    const FieldIr& descriptor = fields[field->second];
    if (!AddUint64Checked(descriptor.wire.text_min_length, minimum) ||
        !AddUint64Checked(descriptor.wire.text_max_length, maximum)) {
      return SetDiagnostic(
          diagnostic, CompileStage::DOMAIN_VALIDATION, CompileError::ASCII_FIELD_LENGTH_INVALID,
          descriptor.wire.origin.json_pointer, "text record length arithmetic overflows");
    }
    if (descriptor.wire.text_min_length != descriptor.wire.text_max_length &&
        index + 1U < action.segments.size() &&
        action.segments[index + 1U].kind != TextSegmentKind::LITERAL) {
      return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                           CompileError::ASCII_FIELD_BOUNDARY_AMBIGUOUS,
                           segment.origin.json_pointer,
                           "a non-trailing variable text field requires an immediate literal");
    }
  }
  action.min_record_length = minimum;
  action.max_record_length = maximum;
  if (!AddSizeChecked(action.segments.size(), requirements.total_text_segment_count)) {
    return SetDiagnostic(
        diagnostic, CompileStage::DOMAIN_VALIDATION, CompileError::RESOURCE_LIMIT_EXCEEDED,
        action.segments.front().origin.json_pointer, "text segment count overflows this build");
  }
  return true;
}

bool ValidateAsciiMessage(MessageIr& message, ResourceRequirements& requirements,
                          CompileDiagnostic& diagnostic) {
  if (!message.ascii_text.has_value() || !message.matcher_clauses.empty() ||
      !message.bit_containers.empty() || message.integrity.has_value() ||
      message.bounded_payload.has_value()) {
    return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                         CompileError::INTERNAL_CONTRACT_VIOLATION, message.origin.json_pointer,
                         "Schema 0.10 text Message contains a Binary execution descriptor");
  }
  std::unordered_map<std::string, std::size_t> ids;
  ids.reserve(message.fields.size());
  for (std::size_t index = 0U; index < message.fields.size(); ++index) {
    FieldIr& field = message.fields[index];
    if (!ids.emplace(field.id, index).second) {
      return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION, CompileError::DUPLICATE_ID,
                           ChildPointer(field.origin.json_pointer, "id"),
                           "field ID is duplicated within the text message");
    }
    if (field.value_type != ValueType::BYTES || field.wire.codec != WireCodec::ASCII_TEXT) {
      return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                           CompileError::ASCII_FIELD_REFERENCE_INVALID, field.origin.json_pointer,
                           "text Message fields must be ASCII BYTES fields");
    }
    if (field.wire.text_min_length > field.wire.text_max_length) {
      return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                           CompileError::ASCII_FIELD_LENGTH_INVALID,
                           ChildPointer(field.wire.origin.json_pointer, "min_byte_length"),
                           "min_byte_length must not exceed max_byte_length");
    }
  }
  std::vector<bool> decoded(message.fields.size(), false);
  std::vector<bool> encoded(message.fields.size(), false);
  AsciiTextLayoutIr& layout = *message.ascii_text;
  if (layout.decode.has_value() &&
      !ValidateTextAction(*layout.decode, ids, message.fields, decoded, requirements, diagnostic)) {
    return false;
  }
  if (layout.encode.has_value() &&
      !ValidateTextAction(*layout.encode, ids, message.fields, encoded, requirements, diagnostic)) {
    return false;
  }
  for (std::size_t index = 0U; index < message.fields.size(); ++index) {
    const bool encode_declared = !message.fields[index].encode.origin.json_pointer.empty();
    if (!decoded[index] && !encoded[index]) {
      return SetDiagnostic(
          diagnostic, CompileStage::DOMAIN_VALIDATION, CompileError::ASCII_FIELD_REFERENCE_INVALID,
          message.fields[index].origin.json_pointer, "text field is not referenced by any action");
    }
    if (encoded[index] != encode_declared) {
      return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                           CompileError::ASCII_FIELD_REFERENCE_INVALID,
                           message.fields[index].origin.json_pointer,
                           encoded[index] ? "encode field requires encode.source input"
                                          : "Decode-only field must omit encode");
    }
  }
  const std::uint64_t decode_max =
      layout.decode.has_value() ? layout.decode->max_record_length : 0U;
  const std::uint64_t encode_max =
      layout.encode.has_value() ? layout.encode->max_record_length : 0U;
  message.frame_length_bytes = (std::max)(decode_max, encode_max);
  if (message.frame_length_bytes == 0U) {
    return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                         CompileError::ASCII_FIELD_LENGTH_INVALID, layout.origin.json_pointer,
                         "text Message maximum record length must be non-zero");
  }
  requirements.max_frame_bytes =
      (std::max)(requirements.max_frame_bytes, message.frame_length_bytes);
  if (!AddSizeChecked(message.fields.size(), requirements.total_field_count)) {
    return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                         CompileError::RESOURCE_LIMIT_EXCEEDED, message.origin.json_pointer,
                         "text field count overflows this build");
  }
  return true;
}

bool FieldAllowsAscii(const FieldIr& field, std::uint8_t character) noexcept {
  const std::uint64_t mask = std::uint64_t{1U} << (character % 64U);
  const std::uint64_t word =
      character < 64U ? field.wire.allowed_ascii_low : field.wire.allowed_ascii_high;
  return (word & mask) != 0U;
}

bool AdvanceCrLfStates(std::uint8_t states, const FieldIr& field, std::uint8_t& output) noexcept {
  output = 0U;
  for (std::uint16_t value = 0U; value <= 0x7FU; ++value) {
    const auto byte = static_cast<std::uint8_t>(value);
    if (!FieldAllowsAscii(field, byte)) continue;
    if ((states & 1U) != 0U) output |= byte == 0x0DU ? 2U : 1U;
    if ((states & 2U) != 0U) {
      if (byte == 0x0AU) return false;
      output |= byte == 0x0DU ? 2U : 1U;
    }
  }
  return output != 0U;
}

bool AdvanceCrLfByte(std::uint8_t& states, std::uint8_t byte) noexcept {
  if ((states & 2U) != 0U && byte == 0x0AU) return false;
  states = byte == 0x0DU ? 2U : 1U;
  return true;
}

// 根据 literal 和字段允许字符集合证明首次 CRLF 只在记录末尾；不执行运行时 Decode。
bool ProveAsciiCrLfBoundary(const TextActionIr& action, const std::vector<FieldIr>& fields) {
  if (action.segments.empty()) return false;
  const TextSegmentIr& final_segment = action.segments.back();
  if (final_segment.kind != TextSegmentKind::LITERAL || final_segment.literal.size() < 2U ||
      final_segment.literal[final_segment.literal.size() - 2U] != 0x0DU ||
      final_segment.literal.back() != 0x0AU) {
    return false;
  }
  std::uint8_t states = 1U;
  for (std::size_t segment_index = 0U; segment_index < action.segments.size(); ++segment_index) {
    const TextSegmentIr& segment = action.segments[segment_index];
    if (segment.kind == TextSegmentKind::LITERAL) {
      std::size_t byte_count = segment.literal.size();
      if (segment_index + 1U == action.segments.size()) byte_count -= 2U;
      for (std::size_t index = 0U; index < byte_count; ++index) {
        if (!AdvanceCrLfByte(states, segment.literal[index])) return false;
      }
      continue;
    }
    if (segment.field_index >= fields.size()) return false;
    const FieldIr& field = fields[segment.field_index];
    std::uint8_t exact = states;
    std::uint8_t accepted = 0U;
    for (std::uint64_t count = 0U;; ++count) {
      if (count >= field.wire.text_min_length) accepted |= exact;
      if (count == field.wire.text_max_length) break;
      std::uint8_t next = 0U;
      if (!AdvanceCrLfStates(exact, field, next)) return false;
      if (next == exact) {
        if (field.wire.text_max_length >= field.wire.text_min_length) accepted |= next;
        break;
      }
      exact = next;
    }
    if (accepted == 0U) return false;
    states = accepted;
  }
  return true;
}

// 结构解析成功不等于布局可执行：这里解析局部引用、检查范围/所有权及确定字节冲突，
// 同时累计资源需求；完整通过后才允许包级引用解析与验证凭证发布。
bool ValidateMessageDomain(MessageIr& message, ResourceRequirements& requirements,
                           CompileDiagnostic& diagnostic) {
  if (message.ascii_text.has_value()) {
    return ValidateAsciiMessage(message, requirements, diagnostic);
  }
  if (message.bounded_payload.has_value()) {
    BoundedPayloadIr& layout = *message.bounded_payload;
    if (layout.min_payload_length > layout.max_payload_length) {
      return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                           CompileError::VALUE_NOT_REPRESENTABLE,
                           ChildPointer(layout.origin.json_pointer, "min_payload_bytes"),
                           "min_payload_bytes must not exceed max_payload_bytes");
    }
    layout.trailer_length = 0U;
    if (message.integrity.has_value()) {
      layout.trailer_length = message.integrity->algorithm == IntegrityAlgorithm::SUM8
                                  ? 1U
                                  : static_cast<std::uint64_t>(message.integrity->crc_width / 8U);
    }
    if (layout.min_payload_length >
            std::numeric_limits<std::uint64_t>::max() - layout.header_length ||
        layout.max_payload_length >
            std::numeric_limits<std::uint64_t>::max() - layout.header_length ||
        layout.trailer_length > std::numeric_limits<std::uint64_t>::max() - layout.header_length -
                                    layout.min_payload_length ||
        layout.trailer_length > std::numeric_limits<std::uint64_t>::max() - layout.header_length -
                                    layout.max_payload_length) {
      return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                           CompileError::FIELD_OUT_OF_BOUNDS, layout.origin.json_pointer,
                           "bounded payload frame length arithmetic overflows");
    }
    layout.min_frame_length =
        layout.header_length + layout.min_payload_length + layout.trailer_length;
    layout.max_frame_length =
        layout.header_length + layout.max_payload_length + layout.trailer_length;
    message.frame_length_bytes = layout.max_frame_length;
    std::size_t payload_matches = 0U;
    for (std::size_t index = 0U; index < message.fields.size(); ++index) {
      FieldIr& field = message.fields[index];
      if (field.id != layout.payload_field_id) continue;
      ++payload_matches;
      layout.payload_field_index = index;
      if (field.value_type != ValueType::BYTES || field.wire.codec != WireCodec::BYTES ||
          field.wire.byte_offset != layout.header_length || field.wire.byte_width != 0U ||
          field.encode.source != EncodeSource::INPUT || field.conversion.has_value()) {
        return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                             CompileError::UNSUPPORTED_FEATURE, field.wire.origin.json_pointer,
                             "bounded payload field must be input BYTES at header_length_bytes and "
                             "omit byte_length");
      }
      field.wire.byte_width = layout.max_payload_length;
    }
    if (payload_matches != 1U) {
      return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                           CompileError::UNKNOWN_REFERENCE,
                           ChildPointer(layout.origin.json_pointer, "payload_field_id"),
                           "payload_field_id must resolve exactly once in its Message");
    }
  }
  if (!AddSizeChecked(message.fields.size(), requirements.total_field_count) ||
      !AddSizeChecked(message.matcher_clauses.size(), requirements.total_matcher_count) ||
      !AddSizeChecked(message.bit_containers.size(), requirements.total_bit_container_count) ||
      (message.integrity.has_value() &&
       !AddSizeChecked(1U, requirements.total_integrity_rule_count))
      || (std::any_of(message.fields.begin(), message.fields.end(),
                      [](const FieldIr& field) { return field.computed_length.has_value(); }) &&
          !AddSizeChecked(1U, requirements.total_computed_length_count))
  ) {
    return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                         CompileError::INTERNAL_CONTRACT_VIOLATION, message.origin.json_pointer,
                         "resource count overflow");
  }
  requirements.max_frame_bytes =
      (std::max)(requirements.max_frame_bytes, message.frame_length_bytes);

  std::unordered_set<std::string> field_ids;
  field_ids.reserve(message.fields.size());
  struct FieldSpan {
    std::uint64_t begin = 0U;
    std::uint64_t end = 0U;
    const FieldIr* field = nullptr;
  };
  std::vector<FieldSpan> spans;
  spans.reserve(message.fields.size() + message.bit_containers.size());
  std::size_t computed_length_count = 0U;

  std::unordered_map<std::string, std::size_t> container_ids;
  std::vector<std::uint64_t> member_masks(message.bit_containers.size(), 0U);
  std::vector<std::size_t> member_counts(message.bit_containers.size(), 0U);
  for (std::size_t index = 0U; index < message.bit_containers.size(); ++index) {
    BitContainerIr& container = message.bit_containers[index];
    if (!container_ids.emplace(container.id, index).second) {
      return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION, CompileError::DUPLICATE_ID,
                           ChildPointer(container.origin.json_pointer, "id"),
                           "bit container ID is duplicated within the message");
    }
    if (container.byte_width > std::numeric_limits<std::uint64_t>::max() - container.byte_offset ||
        container.byte_offset + container.byte_width > message.frame_length_bytes) {
      return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                           CompileError::FIELD_OUT_OF_BOUNDS, container.origin.json_pointer,
                           "bit container byte range exceeds message frame_length_bytes");
    }
    if (message.bounded_payload.has_value() &&
        (container.byte_offset > message.bounded_payload->header_length ||
         container.byte_width > message.bounded_payload->header_length - container.byte_offset)) {
      return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                           CompileError::FIELD_OUT_OF_BOUNDS, container.origin.json_pointer,
                           "bit container must be fully inside the bounded payload header");
    }
    if (!FitsUnsignedWidth(container.base_value, container.byte_width)) {
      return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                           CompileError::VALUE_NOT_REPRESENTABLE,
                           ChildPointer(container.origin.json_pointer, "base_value"),
                           "bit container base_value does not fit its width");
    }
    spans.push_back(
        FieldSpan{container.byte_offset, container.byte_offset + container.byte_width, nullptr});
  }

  for (FieldIr& field : message.fields) {
    if (!field_ids.emplace(field.id).second) {
      return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION, CompileError::DUPLICATE_ID,
                           ChildPointer(field.origin.json_pointer, "id"),
                           "field ID is duplicated within the message");
    }
    if (field.wire.codec == WireCodec::BITFIELD) {
      const auto container = container_ids.find(field.wire.container_id);
      if (container == container_ids.end()) {
        return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                             CompileError::UNKNOWN_REFERENCE,
                             ChildPointer(field.wire.origin.json_pointer, "container_id"),
                             "bitfield references an unknown bit container");
      }
      field.wire.bit_container_index = container->second;
      const BitContainerIr& container_ir = message.bit_containers[container->second];
      const std::uint64_t container_bits = container_ir.byte_width * 8U;
      if (field.wire.bit_width > container_bits ||
          field.wire.bit_offset > container_bits - field.wire.bit_width) {
        return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                             CompileError::FIELD_OUT_OF_BOUNDS, field.wire.origin.json_pointer,
                             "bitfield range exceeds its bit container");
      }
      if (field.value_type == ValueType::BOOL && field.wire.bit_width != 1U) {
        return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                             CompileError::VALUE_NOT_REPRESENTABLE,
                             ChildPointer(field.wire.origin.json_pointer, "bit_width"),
                             "BOOL bitfield must have bit_width 1");
      }
      const std::uint64_t shift =
          container_ir.bit_numbering == BitNumbering::LSB0
              ? field.wire.bit_offset
              : container_bits - field.wire.bit_offset - field.wire.bit_width;
      const std::uint64_t mask =
          field.wire.bit_width == 64U
              ? std::numeric_limits<std::uint64_t>::max()
              : ((std::uint64_t{1U} << static_cast<unsigned>(field.wire.bit_width)) - 1U)
                    << static_cast<unsigned>(shift);
      if ((member_masks[container->second] & mask) != 0U) {
        return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                             CompileError::FIELD_OVERLAP, field.origin.json_pointer,
                             "bitfield members overlap within their container");
      }
      member_masks[container->second] |= mask;
      ++member_counts[container->second];
    } else if (field.wire.byte_width >
                   std::numeric_limits<std::uint64_t>::max() - field.wire.byte_offset ||
               field.wire.byte_offset + field.wire.byte_width > message.frame_length_bytes) {
      return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                           CompileError::FIELD_OUT_OF_BOUNDS, field.wire.origin.json_pointer,
                           "field byte range exceeds message frame_length_bytes");
    }
    if (message.bounded_payload.has_value() &&
        &field != &message.fields[message.bounded_payload->payload_field_index]) {
      if (field.wire.codec == WireCodec::BYTES && field.wire.byte_width == 0U) {
        return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                             CompileError::UNSUPPORTED_FEATURE, field.wire.origin.json_pointer,
                             "only the bounded payload field may omit byte_length");
      }
      if (field.wire.codec != WireCodec::BITFIELD &&
          field.wire.byte_offset + field.wire.byte_width > message.bounded_payload->header_length) {
        return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                             CompileError::FIELD_OUT_OF_BOUNDS, field.wire.origin.json_pointer,
                             "non-payload field must be fully inside the bounded payload header");
      }
    }
    if (field.wire.codec != WireCodec::BITFIELD) {
      spans.push_back(FieldSpan{field.wire.byte_offset,
                                field.wire.byte_offset + field.wire.byte_width, &field});
    }

    if (field.computed_length.has_value()) {
      ++computed_length_count;
      const ComputedLengthIr& computed = *field.computed_length;
      if (computed_length_count > 1U) {
        return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                             CompileError::UNSUPPORTED_FEATURE, computed.origin.json_pointer,
                             "a message may contain at most one computed length field");
      }
      if (field.value_type != ValueType::UINT64 ||
          field.wire.codec != WireCodec::UNSIGNED_INTEGER ||
          field.encode.source != EncodeSource::COMPUTED ||
          field.encode.constant_value.has_value() ||
          field.encode.signed_constant_value.has_value() || field.conversion.has_value() ||
          !field.enum_entries.empty() ||
          (field.wire.byte_width != 1U && field.wire.byte_width != 2U &&
           field.wire.byte_width != 4U) ||
          (field.wire.byte_width == 1U && field.wire.byte_order != ByteOrder::NOT_APPLICABLE) ||
          (field.wire.byte_width != 1U && field.wire.byte_order != ByteOrder::BIG &&
           field.wire.byte_order != ByteOrder::LITTLE)) {
        return SetDiagnostic(
            diagnostic, CompileStage::DOMAIN_VALIDATION, CompileError::UNSUPPORTED_FEATURE,
            computed.origin.json_pointer,
            "computed length requires a byte-aligned UINT64 field of width 1, 2, or 4");
      }
      std::uint64_t expected = message.frame_length_bytes;
      if (computed.scope == ComputedLengthScope::REGION) {
        if (message.bounded_payload.has_value()) {
          return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                               CompileError::UNSUPPORTED_FEATURE, computed.origin.json_pointer,
                               "bounded payload length supports only frame or payload scope");
        }
        if (computed.range_length == 0U) {
          return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                               CompileError::FIELD_OUT_OF_BOUNDS,
                               ChildPointer(computed.range_origin.json_pointer, "byte_length"),
                               "computed length range must contain at least one byte");
        }
        if (computed.range_offset > message.frame_length_bytes ||
            computed.range_length > message.frame_length_bytes - computed.range_offset) {
          return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                               CompileError::FIELD_OUT_OF_BOUNDS,
                               computed.range_origin.json_pointer,
                               "computed length range exceeds message frame_length_bytes");
        }
        expected = computed.range_length;
      }
      if (computed.scope == ComputedLengthScope::PAYLOAD) {
        if (!message.bounded_payload.has_value()) {
          return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                               CompileError::UNSUPPORTED_FEATURE, computed.origin.json_pointer,
                               "payload length scope requires a bounded payload Message");
        }
        expected = message.bounded_payload->max_payload_length;
      }
      if (message.bounded_payload.has_value() &&
          field.wire.byte_offset + field.wire.byte_width > message.bounded_payload->header_length) {
        return SetDiagnostic(
            diagnostic, CompileStage::DOMAIN_VALIDATION, CompileError::FIELD_OUT_OF_BOUNDS,
            field.wire.origin.json_pointer,
            "computed length storage must be fully inside the bounded payload header");
      }
      if (!FitsUnsignedWidth(expected, field.wire.byte_width)) {
        return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                             CompileError::VALUE_NOT_REPRESENTABLE, computed.origin.json_pointer,
                             "computed length does not fit the configured wire width");
      }
    } else if (field.encode.source == EncodeSource::COMPUTED) {
      return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                           CompileError::INTERNAL_CONTRACT_VIOLATION,
                           field.encode.origin.json_pointer,
                           "computed encode source is missing its length descriptor");
    }

    if (field.encode.constant_value.has_value() &&
        !(field.wire.codec == WireCodec::BITFIELD
              ? FitsUnsignedBits(*field.encode.constant_value, field.wire.bit_width)
              : FitsUnsignedWidth(*field.encode.constant_value, field.wire.byte_width))) {
      return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                           CompileError::VALUE_NOT_REPRESENTABLE,
                           ChildPointer(field.encode.origin.json_pointer, "value"),
                           "constant value does not fit the configured wire width");
    }
    if (field.encode.signed_constant_value.has_value() &&
        !FitsSignedWidth(*field.encode.signed_constant_value, field.wire.byte_width)) {
      return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                           CompileError::VALUE_NOT_REPRESENTABLE,
                           ChildPointer(field.encode.origin.json_pointer, "value"),
                           "signed constant value does not fit the configured wire width");
    }

    if (field.conversion.has_value()) {
      if (!AddSizeChecked(1U, requirements.total_conversion_count)) {
        return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                             CompileError::INTERNAL_CONTRACT_VIOLATION,
                             field.conversion->origin.json_pointer, "conversion count overflow");
      }
      if ((field.value_type != ValueType::UINT64 && field.value_type != ValueType::INT64) ||
          field.wire.codec != WireCodec::UNSIGNED_INTEGER ||
          field.encode.source != EncodeSource::INPUT) {
        const std::string pointer = field.encode.source != EncodeSource::INPUT
                                        ? ChildPointer(field.encode.origin.json_pointer, "source")
                                        : field.conversion->origin.json_pointer;
        return SetDiagnostic(
            diagnostic, CompileStage::DOMAIN_VALIDATION, CompileError::UNSUPPORTED_FEATURE, pointer,
            "linear conversion requires an input byte-aligned UINT64 or INT64 field");
      }
      const auto derived = protocol_plan::detail::DeriveLinearConversion(
          field.value_type, field.conversion->scale.numerator, field.conversion->scale.denominator,
          field.conversion->bias.numerator, field.conversion->bias.denominator,
          field.conversion->derived);
      if (derived != protocol_plan::detail::DecimalDescriptorError::NONE) {
        const bool zero_scale =
            derived == protocol_plan::detail::DecimalDescriptorError::ZERO_SCALE;
        const bool invalid_scale =
            derived == protocol_plan::detail::DecimalDescriptorError::NON_TERMINATING_SCALE;
        const bool invalid_bias =
            derived == protocol_plan::detail::DecimalDescriptorError::NON_TERMINATING_BIAS;
        const std::string pointer =
            zero_scale ? ChildPointer(field.conversion->scale.origin.json_pointer, "numerator")
            : invalid_scale
                ? ChildPointer(field.conversion->scale.origin.json_pointer, "denominator")
            : invalid_bias ? ChildPointer(field.conversion->bias.origin.json_pointer, "denominator")
                           : field.conversion->origin.json_pointer;
        return SetDiagnostic(
            diagnostic, CompileStage::DOMAIN_VALIDATION,
            derived == protocol_plan::detail::DecimalDescriptorError::ARITHMETIC_OVERFLOW
                ? CompileError::INTERNAL_CONTRACT_VIOLATION
                : CompileError::VALUE_NOT_REPRESENTABLE,
            pointer,
            zero_scale ? "conversion scale numerator must not be zero"
                       : "conversion rational must be an exact decimal with at most 18 places");
      }
    }

    if (field.value_type == ValueType::ENUM) {
      if (!AddSizeChecked(field.enum_entries.size(), requirements.total_enum_entry_count)) {
        return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                             CompileError::INTERNAL_CONTRACT_VIOLATION, field.origin.json_pointer,
                             "enum entry count overflow");
      }
      std::unordered_set<std::string> enum_ids;
      std::unordered_set<std::uint64_t> enum_values;
      enum_ids.reserve(field.enum_entries.size());
      enum_values.reserve(field.enum_entries.size());
      for (const EnumEntryIr& entry : field.enum_entries) {
        if (!enum_ids.emplace(entry.id).second || !enum_values.emplace(entry.raw_value).second) {
          return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                               CompileError::DUPLICATE_ID, entry.origin.json_pointer,
                               "enum entry ID and raw value must both be unique");
        }
        if (!(field.wire.codec == WireCodec::BITFIELD
                  ? FitsUnsignedBits(entry.raw_value, field.wire.bit_width)
                  : FitsUnsignedWidth(entry.raw_value, field.wire.byte_width))) {
          return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                               CompileError::VALUE_NOT_REPRESENTABLE,
                               ChildPointer(entry.origin.json_pointer, "raw_value"),
                               "enum raw value does not fit the configured wire width");
        }
      }
    }
  }

  if (message.bounded_payload.has_value() && computed_length_count != 1U) {
    return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                         CompileError::UNSUPPORTED_FEATURE,
                         message.bounded_payload->origin.json_pointer,
                         "bounded payload Message requires exactly one computed length field");
  }

  for (std::size_t index = 0U; index < member_counts.size(); ++index) {
    if (member_counts[index] == 0U) {
      return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION, CompileError::EMPTY_ARRAY,
                           message.bit_containers[index].origin.json_pointer,
                           "bit container must have at least one member field");
    }
  }

  std::sort(spans.begin(), spans.end(), [](const FieldSpan& left, const FieldSpan& right) {
    if (left.begin != right.begin) {
      return left.begin < right.begin;
    }
    return left.end < right.end;
  });
  for (std::size_t index = 1U; index < spans.size(); ++index) {
    if (spans[index].begin < spans[index - 1U].end) {
      return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION, CompileError::FIELD_OVERLAP,
                           spans[index].field != nullptr ? spans[index].field->origin.json_pointer
                                                         : message.origin.json_pointer,
                           "ordinary fields and bit container byte ranges must not overlap");
    }
  }

  if (message.integrity.has_value()) {
    const IntegrityIr& integrity = *message.integrity;
    std::uint64_t storage_width = 1U;
    if (integrity.algorithm == IntegrityAlgorithm::CRC) {
      storage_width = static_cast<std::uint64_t>(integrity.crc_width / 8U);
      const std::uint32_t width_mask = integrity.crc_width == 16U ? 0xFFFFU : 0xFFFFFFFFU;
      if ((integrity.crc_width != 16U && integrity.crc_width != 32U) ||
          integrity.crc_polynomial == 0U || (integrity.crc_polynomial & 1U) == 0U ||
          (integrity.crc_polynomial & ~width_mask) != 0U ||
          (integrity.crc_initial_value & ~width_mask) != 0U ||
          (integrity.crc_xor_output & ~width_mask) != 0U ||
          (integrity.storage_byte_order != ByteOrder::BIG &&
           integrity.storage_byte_order != ByteOrder::LITTLE)) {
        return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                             CompileError::INVALID_ENUM_VALUE, integrity.origin.json_pointer,
                             "CRC parameters are outside the frozen CRC-16/CRC-32 domain");
      }
    }
    if (message.bounded_payload.has_value()) {
      const BoundedPayloadIr& layout = *message.bounded_payload;
      if (!integrity.storage_at_payload_end) {
        return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                             CompileError::INTEGRITY_STORAGE_OUT_OF_BOUNDS,
                             integrity.storage_origin.json_pointer,
                             "bounded payload integrity storage must anchor at payload_end");
      }
      if (integrity.range_ends_at_payload) {
        if (integrity.range_offset > layout.header_length) {
          return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                               CompileError::INTEGRITY_RANGE_OUT_OF_BOUNDS,
                               ChildPointer(integrity.range_origin.json_pointer, "byte_offset"),
                               "dynamic integrity range must start at or before the payload");
        }
      } else if (integrity.range_length == 0U ||
                 integrity.range_offset > layout.min_frame_length - layout.trailer_length ||
                 integrity.range_length >
                     layout.min_frame_length - layout.trailer_length - integrity.range_offset) {
        return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                             CompileError::INTEGRITY_RANGE_OUT_OF_BOUNDS,
                             integrity.range_origin.json_pointer,
                             "fixed integrity range must fit before every possible payload_end");
      }
    } else
    {
      if (integrity.range_length == 0U) {
        return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                             CompileError::INTEGRITY_RANGE_OUT_OF_BOUNDS,
                             ChildPointer(integrity.range_origin.json_pointer, "byte_length"),
                             "integrity range must contain at least one byte");
      }
      if (integrity.range_offset > message.frame_length_bytes ||
          integrity.range_length > message.frame_length_bytes - integrity.range_offset) {
        return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                             CompileError::INTEGRITY_RANGE_OUT_OF_BOUNDS,
                             integrity.range_origin.json_pointer,
                             "integrity range exceeds message frame_length_bytes");
      }
      if (integrity.storage_offset > message.frame_length_bytes ||
          storage_width > message.frame_length_bytes - integrity.storage_offset) {
        return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                             CompileError::INTEGRITY_STORAGE_OUT_OF_BOUNDS,
                             ChildPointer(integrity.storage_origin.json_pointer, "byte_offset"),
                             "integrity storage exceeds message frame_length_bytes");
      }
      const std::uint64_t range_end = integrity.range_offset + integrity.range_length;
      const std::uint64_t storage_end = integrity.storage_offset + storage_width;
      if (integrity.storage_offset < range_end && integrity.range_offset < storage_end) {
        return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                             CompileError::INTEGRITY_SELF_INCLUDED,
                             ChildPointer(integrity.storage_origin.json_pointer, "byte_offset"),
                             "integrity storage must be outside its covered range");
      }
      for (const FieldSpan& span : spans) {
        if (integrity.storage_offset < span.end && span.begin < storage_end) {
          return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                               CompileError::INTEGRITY_STORAGE_CONFLICT,
                               ChildPointer(integrity.storage_origin.json_pointer, "byte_offset"),
                               "integrity storage overlaps a field or bit container");
        }
      }
    }
  }

  std::unordered_map<std::uint64_t, std::uint8_t> fixed_matcher_bytes;
  for (const MatcherClauseIr& matcher : message.matcher_clauses) {
    if (matcher.kind == MatcherKind::FRAME_LENGTH_EQUALS) {
      if (message.bounded_payload.has_value()) {
        return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                             CompileError::MATCHER_CONFLICT, matcher.origin.json_pointer,
                             "bounded payload Message must not declare frame_length_equals");
      }
      if (matcher.length_bytes != message.frame_length_bytes) {
        return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                             CompileError::MATCHER_CONFLICT,
                             ChildPointer(matcher.origin.json_pointer, "length_bytes"),
                             "frame length matcher conflicts with frame_length_bytes");
      }
      continue;
    }
    if (matcher.bytes.size() > std::numeric_limits<std::uint64_t>::max() - matcher.byte_offset ||
        matcher.byte_offset + matcher.bytes.size() >
            (message.bounded_payload.has_value() ? message.bounded_payload->header_length :
                                                 message.frame_length_bytes
             )
    ) {
      return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                           CompileError::MATCHER_OUT_OF_BOUNDS, matcher.origin.json_pointer,
                           "fixed byte matcher exceeds message frame_length_bytes");
    }
    for (std::size_t byte_index = 0U; byte_index < matcher.bytes.size(); ++byte_index) {
      const std::uint64_t absolute_offset = matcher.byte_offset + byte_index;
      const auto [iterator, inserted] =
          fixed_matcher_bytes.emplace(absolute_offset, matcher.bytes[byte_index]);
      if (!inserted && iterator->second != matcher.bytes[byte_index]) {
        return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                             CompileError::MATCHER_CONFLICT, matcher.origin.json_pointer,
                             "fixed byte matcher clauses contradict each other");
      }
    }
  }
  if (message.bounded_payload.has_value() && fixed_matcher_bytes.empty()) {
    return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                         CompileError::MATCHER_CONFLICT, message.origin.json_pointer,
                         "bounded payload Message requires at least one fixed_bytes matcher");
  }

  for (const FieldIr& field : message.fields) {
    if (!field.computed_length.has_value()) {
      continue;
    }
    for (std::uint64_t index = 0U; index < field.wire.byte_width; ++index) {
      if (fixed_matcher_bytes.find(field.wire.byte_offset + index) != fixed_matcher_bytes.end()) {
        return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                             CompileError::MATCHER_CONFLICT, field.wire.origin.json_pointer,
                             "computed length storage overlaps a fixed_bytes matcher");
      }
    }
  }

  if (message.integrity.has_value()) {
    std::uint64_t storage_width = 1U;
    if (message.integrity->algorithm == IntegrityAlgorithm::CRC) {
      storage_width = static_cast<std::uint64_t>(message.integrity->crc_width / 8U);
    }
    for (std::uint64_t index = 0U;
         !message.bounded_payload.has_value() &&
         index < storage_width;
         ++index) {
      if (fixed_matcher_bytes.find(message.integrity->storage_offset + index) ==
          fixed_matcher_bytes.end()) {
        continue;
      }
      return SetDiagnostic(
          diagnostic, CompileStage::DOMAIN_VALIDATION, CompileError::INTEGRITY_STORAGE_CONFLICT,
          ChildPointer(message.integrity->storage_origin.json_pointer, "byte_offset"),
          "integrity storage overlaps a fixed_bytes matcher");
    }
  }

  for (const FieldIr& field : message.fields) {
    if (field.wire.codec == WireCodec::BITFIELD ||
        (field.value_type != ValueType::UINT64 && field.value_type != ValueType::INT64) ||
        (!field.encode.constant_value.has_value() &&
         !field.encode.signed_constant_value.has_value())) {
      continue;
    }
    const std::uint64_t encoded =
        field.value_type == ValueType::INT64
            ? static_cast<std::uint64_t>(*field.encode.signed_constant_value)
            : *field.encode.constant_value;
    for (std::uint64_t byte_index = 0U; byte_index < field.wire.byte_width; ++byte_index) {
      const auto matcher_byte = fixed_matcher_bytes.find(field.wire.byte_offset + byte_index);
      if (matcher_byte == fixed_matcher_bytes.end()) {
        continue;
      }
      const std::uint8_t encoded_byte = EncodeUnsignedConstantByte(
          encoded, field.wire.byte_width, field.wire.byte_order, byte_index);
      if (matcher_byte->second != encoded_byte) {
        return SetDiagnostic(
            diagnostic, CompileStage::DOMAIN_VALIDATION, CompileError::MATCHER_CONFLICT,
            ChildPointer(field.encode.origin.json_pointer, "value"),
            "fixed byte matcher conflicts with the encoded integer constant field bytes");
      }
    }
  }

  // 只按 Encode 确定的位检查 Matcher：常量成员及 base_value 保留位确定，动态成员不确定。
  // 这是生成侧冲突检查，不把 base_value 引入 Decode 的业务约束。
  std::vector<std::uint64_t> determined_masks(message.bit_containers.size(), 0U);
  std::vector<std::uint64_t> determined_values(message.bit_containers.size(), 0U);
  std::vector<std::uint64_t> constant_masks(message.bit_containers.size(), 0U);
  for (std::size_t index = 0U; index < message.bit_containers.size(); ++index) {
    determined_masks[index] = BitWidthMask(message.bit_containers[index].byte_width);
    determined_values[index] = message.bit_containers[index].base_value;
  }
  for (const FieldIr& field : message.fields) {
    if (field.wire.codec != WireCodec::BITFIELD) {
      continue;
    }
    const BitContainerIr& container = message.bit_containers[field.wire.bit_container_index];
    const std::uint64_t container_bits = container.byte_width * 8U;
    const std::uint64_t shift = container.bit_numbering == BitNumbering::LSB0
                                    ? field.wire.bit_offset
                                    : container_bits - field.wire.bit_offset - field.wire.bit_width;
    const std::uint64_t low_mask = field.wire.bit_width == 64U
                                       ? (std::numeric_limits<std::uint64_t>::max)()
                                       : (std::uint64_t{1U} << field.wire.bit_width) - 1U;
    const std::uint64_t member_mask = low_mask << shift;
    if (field.encode.source == EncodeSource::INPUT) {
      determined_masks[field.wire.bit_container_index] &= ~member_mask;
    } else {
      determined_values[field.wire.bit_container_index] =
          (determined_values[field.wire.bit_container_index] & ~member_mask) |
          ((*field.encode.constant_value << shift) & member_mask);
      constant_masks[field.wire.bit_container_index] |= member_mask;
    }
  }
  for (std::size_t container_index = 0U; container_index < message.bit_containers.size();
       ++container_index) {
    const BitContainerIr& container = message.bit_containers[container_index];
    for (std::uint64_t byte_index = 0U; byte_index < container.byte_width; ++byte_index) {
      const auto matcher = fixed_matcher_bytes.find(container.byte_offset + byte_index);
      if (matcher == fixed_matcher_bytes.end()) {
        continue;
      }
      const std::uint64_t logical_byte = container.byte_order == ByteOrder::BIG
                                             ? container.byte_width - 1U - byte_index
                                             : byte_index;
      const unsigned shift = static_cast<unsigned>(logical_byte * 8U);
      const auto mask = static_cast<std::uint8_t>(determined_masks[container_index] >> shift);
      const auto value = static_cast<std::uint8_t>(determined_values[container_index] >> shift);
      const auto mismatch = static_cast<std::uint8_t>((matcher->second ^ value) & mask);
      if (mismatch == 0U) {
        continue;
      }
      std::string pointer = ChildPointer(container.origin.json_pointer, "base_value");
      const std::uint64_t mismatch_mask = static_cast<std::uint64_t>(mismatch) << shift;
      if ((constant_masks[container_index] & mismatch_mask) != 0U) {
        for (const FieldIr& field : message.fields) {
          if (field.wire.codec != WireCodec::BITFIELD ||
              field.wire.bit_container_index != container_index ||
              !field.encode.constant_value.has_value()) {
            continue;
          }
          const std::uint64_t field_shift =
              container.bit_numbering == BitNumbering::LSB0
                  ? field.wire.bit_offset
                  : container.byte_width * 8U - field.wire.bit_offset - field.wire.bit_width;
          const std::uint64_t field_low_mask =
              field.wire.bit_width == 64U ? (std::numeric_limits<std::uint64_t>::max)()
                                          : (std::uint64_t{1U} << field.wire.bit_width) - 1U;
          if (((field_low_mask << field_shift) & mismatch_mask) != 0U) {
            pointer = ChildPointer(field.encode.origin.json_pointer, "value");
            break;
          }
        }
      }
      return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                           CompileError::MATCHER_CONFLICT, pointer,
                           "fixed byte matcher conflicts with bit container determined bits");
    }
  }

  // 所有字段/容器、固定 Matcher 与校验存储共同覆盖 Frame；变长布局在此检查固定头部。
  // 覆盖不等于允许所有权冲突，重叠写入和校验存储冲突已经在前面分别拒绝。
  struct CoverageSpan {
    std::uint64_t begin = 0U;
    std::uint64_t end = 0U;
  };
  std::vector<CoverageSpan> coverage_spans;
  coverage_spans.reserve(spans.size() + fixed_matcher_bytes.size() +
                         (message.integrity.has_value() ? 1U : 0U));
  std::uint64_t required_coverage = message.frame_length_bytes;
  const bool bounded_payload = message.bounded_payload.has_value();
  if (bounded_payload) required_coverage = message.bounded_payload->header_length;
  for (const FieldSpan& span : spans) {
    if (span.begin < required_coverage) {
      coverage_spans.push_back(CoverageSpan{span.begin, span.end});
    }
  }
  for (const auto& [offset, unused_value] : fixed_matcher_bytes) {
    static_cast<void>(unused_value);
    coverage_spans.push_back(CoverageSpan{offset, offset + 1U});
  }
  if (message.integrity.has_value() && !bounded_payload) {
    std::uint64_t storage_width = 1U;
    if (message.integrity->algorithm == IntegrityAlgorithm::CRC) {
      storage_width = static_cast<std::uint64_t>(message.integrity->crc_width / 8U);
    }
    coverage_spans.push_back(CoverageSpan{message.integrity->storage_offset,
                                          message.integrity->storage_offset + storage_width});
  }
  std::sort(coverage_spans.begin(), coverage_spans.end(),
            [](const CoverageSpan& left, const CoverageSpan& right) {
              if (left.begin != right.begin) {
                return left.begin < right.begin;
              }
              return left.end < right.end;
            });
  std::uint64_t covered_end = 0U;
  for (const CoverageSpan& span : coverage_spans) {
    if (span.begin > covered_end) {
      return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                           CompileError::FRAME_NOT_FULLY_DEFINED, message.origin.json_pointer,
                           "field and fixed matcher ranges do not define every frame byte");
    }
    covered_end = (std::max)(covered_end, span.end);
  }
  if (covered_end != required_coverage) {
    return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                         CompileError::FRAME_NOT_FULLY_DEFINED, message.origin.json_pointer,
                         bounded_payload
                             ? "field and fixed matcher ranges do not define every header byte"
                             : "field and fixed matcher ranges do not define every frame byte");
  }
  return true;
}

}  // namespace

// 按值接管自有 IR；先校验各消息，再按符号 ID 解析包级引用与 Pipeline 方向/候选关系。
// 只有全部成功才移动发布 ValidatedSchemaIr，失败不发布部分验证产物。
DomainValidationResult DomainValidator::Validate(SchemaIr schema) {
  CompileDiagnostic diagnostic;
  std::unordered_map<std::string, std::size_t> framing_index;
  std::unordered_map<std::string, std::size_t> pipeline_index;
  std::unordered_map<std::string, std::size_t> message_index;
  if (!BuildUniqueIdIndex(
          schema.framing_profiles, framing_index,
          [](const FramingProfileIr& item) -> const std::string& {
            return item.origin.json_pointer;
          },
          diagnostic) ||
      !BuildUniqueIdIndex(
          schema.pipelines, pipeline_index,
          [](const PipelineIr& item) -> const std::string& { return item.origin.json_pointer; },
          diagnostic) ||
      !BuildUniqueIdIndex(
          schema.messages, message_index,
          [](const MessageIr& item) -> const std::string& { return item.origin.json_pointer; },
          diagnostic)) {
    return DomainValidationResult::Failure(std::move(diagnostic));
  }

  ResourceRequirements requirements;
  requirements.framing_profile_count = schema.framing_profiles.size();
  requirements.pipeline_count = schema.pipelines.size();
  requirements.message_count = schema.messages.size();
  for (const FramingProfileIr& framing : schema.framing_profiles) {
    if (!ValidateStreamFramingLocal(framing, diagnostic)) {
      return DomainValidationResult::Failure(std::move(diagnostic));
    }
    if (framing.input_kind == InputKind::STREAM_CHUNK) {
      const std::uint64_t frame_limit =
          framing.strategy == FramingStrategy::SYNC_LENGTH_FIELD ? framing.maximum_frame_length
          : framing.strategy == FramingStrategy::ASCII_CRLF ? framing.maximum_frame_length
                                                            : framing.frame_length_bytes;
      if (frame_limit > (std::numeric_limits<std::size_t>::max)()) {
        SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                      CompileError::INTEGER_OUT_OF_RANGE, framing.origin.json_pointer,
                      "stream frame limit cannot be represented by this build");
        return DomainValidationResult::Failure(std::move(diagnostic));
      }
      requirements.max_stream_frame_bytes =
          (std::max)(requirements.max_stream_frame_bytes, static_cast<std::size_t>(frame_limit));
      requirements.max_sync_bytes =
          (std::max)(requirements.max_sync_bytes, framing.sync_bytes.size());
    }
  }
  requirements.max_framing_buffer_bytes = requirements.max_stream_frame_bytes;
  for (MessageIr& message : schema.messages) {
    if (!ValidateMessageDomain(message, requirements, diagnostic)) {
      return DomainValidationResult::Failure(std::move(diagnostic));
    }
  }

  std::vector<ResolvedPipelineIr> resolved_pipelines;
  resolved_pipelines.reserve(schema.pipelines.size());
  for (const PipelineIr& pipeline : schema.pipelines) {
    const auto framing = framing_index.find(pipeline.input_framing_profile_id);
    if (framing == framing_index.end()) {
      SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION, CompileError::UNKNOWN_REFERENCE,
                    ChildPointer(pipeline.origin.json_pointer, "input_framing_profile_id"),
                    "pipeline references an unknown framing profile");
      return DomainValidationResult::Failure(std::move(diagnostic));
    }
    ResolvedPipelineIr resolved;
    resolved.framing_profile_index = framing->second;
    resolved.message_indices.reserve(pipeline.message_ids.size());
    std::unordered_set<std::string> seen_message_ids;
    for (std::size_t reference_index = 0U; reference_index < pipeline.message_ids.size();
         ++reference_index) {
      const std::string& message_id = pipeline.message_ids[reference_index];
      if (!seen_message_ids.emplace(message_id).second) {
        SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                      CompileError::DUPLICATE_REFERENCE,
                      IndexPointer(ChildPointer(pipeline.origin.json_pointer, "message_ids"),
                                   reference_index),
                      "pipeline message reference is duplicated");
        return DomainValidationResult::Failure(std::move(diagnostic));
      }
      const auto message = message_index.find(message_id);
      if (message == message_index.end()) {
        SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION, CompileError::UNKNOWN_REFERENCE,
                      IndexPointer(ChildPointer(pipeline.origin.json_pointer, "message_ids"),
                                   reference_index),
                      "pipeline references an unknown message");
        return DomainValidationResult::Failure(std::move(diagnostic));
      }
      if (schema.messages[message->second].direction_id != pipeline.direction_id) {
        SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION, CompileError::DIRECTION_MISMATCH,
                      IndexPointer(ChildPointer(pipeline.origin.json_pointer, "message_ids"),
                                   reference_index),
                      "pipeline and referenced message direction_id values differ");
        return DomainValidationResult::Failure(std::move(diagnostic));
      }
      // 此处检查同 Pipeline 内结构 Matcher 的交集，不以完整性或业务字段成功消除歧义。
      for (const std::size_t earlier_message_index : resolved.message_indices) {
        if (FixedMatchersCanIntersect(schema.messages[earlier_message_index],
                                      schema.messages[message->second])) {
          SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                        CompileError::AMBIGUOUS_MATCHER,
                        IndexPointer(ChildPointer(pipeline.origin.json_pointer, "message_ids"),
                                     reference_index),
                        "referenced message matcher intersects an earlier message matcher in this "
                        "pipeline");
          return DomainValidationResult::Failure(std::move(diagnostic));
        }
      }
      resolved.message_indices.push_back(message->second);
    }
    const FramingProfileIr& framing_profile = schema.framing_profiles[framing->second];
    if (framing_profile.input_kind == InputKind::STREAM_CHUNK) {
      std::size_t ascii_decode_candidates = 0U;
      for (const std::size_t resolved_message_index : resolved.message_indices) {
        const MessageIr& message = schema.messages[resolved_message_index];
        const auto bounds = MessageFrameBounds(message);
        if (framing_profile.strategy == FramingStrategy::ASCII_CRLF) {
          if (!message.ascii_text.has_value() || !message.ascii_text->decode.has_value()) {
            continue;
          }
          ++ascii_decode_candidates;
          const TextActionIr& decode = *message.ascii_text->decode;
          if (decode.max_record_length > framing_profile.maximum_frame_length) {
            SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                          CompileError::ASCII_STREAM_PROFILE_MISMATCH,
                          ChildPointer(pipeline.origin.json_pointer, "message_ids"),
                          "ASCII stream Decode record exceeds maximum_frame_length");
            return DomainValidationResult::Failure(std::move(diagnostic));
          }
          if (!ProveAsciiCrLfBoundary(decode, message.fields)) {
            SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                          CompileError::ASCII_STREAM_BOUNDARY_UNPROVEN,
                          message.ascii_text->origin.json_pointer,
                          "first CRLF cannot be proven to occur exactly at the Decode record end");
            return DomainValidationResult::Failure(std::move(diagnostic));
          }
          continue;
        }
        if ((framing_profile.strategy == FramingStrategy::FIXED_LENGTH ||
             framing_profile.strategy == FramingStrategy::SYNC_FIXED_LENGTH) &&
            (bounds.first != framing_profile.frame_length_bytes ||
             bounds.second != framing_profile.frame_length_bytes)) {
          SetDiagnostic(
              diagnostic, CompileStage::DOMAIN_VALIDATION, CompileError::FIELD_OUT_OF_BOUNDS,
              ChildPointer(pipeline.origin.json_pointer, "message_ids"),
              "fixed stream profile requires every message to have the same exact length");
          return DomainValidationResult::Failure(std::move(diagnostic));
        }
        if (framing_profile.strategy != FramingStrategy::FIXED_LENGTH &&
            !MessageHasSyncMatcher(message, framing_profile.sync_bytes)) {
          SetDiagnostic(
              diagnostic, CompileStage::DOMAIN_VALIDATION, CompileError::MATCHER_CONFLICT,
              ChildPointer(pipeline.origin.json_pointer, "message_ids"),
              "stream message matcher does not contain the complete offset-zero sync header");
          return DomainValidationResult::Failure(std::move(diagnostic));
        }
        if (framing_profile.strategy == FramingStrategy::SYNC_LENGTH_FIELD &&
            (bounds.first < framing_profile.minimum_frame_length ||
             bounds.second > framing_profile.maximum_frame_length ||
             !MessageHasLengthField(message, framing_profile))) {
          SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                        CompileError::FIELD_OUT_OF_BOUNDS,
                        ChildPointer(pipeline.origin.json_pointer, "message_ids"),
                        "length-field stream profile and referenced message bounds or computed "
                        "length differ");
          return DomainValidationResult::Failure(std::move(diagnostic));
        }
      }
      if (framing_profile.strategy == FramingStrategy::ASCII_CRLF &&
          ascii_decode_candidates == 0U) {
        SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                      CompileError::ASCII_STREAM_PROFILE_MISMATCH,
                      ChildPointer(pipeline.origin.json_pointer, "message_ids"),
                      "ASCII stream Pipeline requires at least one Decode-capable Message");
        return DomainValidationResult::Failure(std::move(diagnostic));
      }
    }
    resolved_pipelines.push_back(std::move(resolved));
  }

  return DomainValidationResult::Success(
      ValidatedSchemaIr{std::move(schema), std::move(resolved_pipelines), requirements});
}

}  // namespace pae::config_compiler
