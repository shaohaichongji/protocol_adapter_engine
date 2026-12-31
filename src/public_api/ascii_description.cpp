#include "pae/compiler.h"

#include <array>
#include <limits>

#include "compiled_state_internal.h"

namespace pae {
namespace {

namespace plan = protocol_plan;
using public_api_internal::IsAsciiMessage;

// 【文本描述 01】先分清发送和接收模板，再查询各自引用的字段。
const plan::TextActionExecutionPlan* SelectAsciiAction(const plan::MessageExecutionPlan& message,
                                                       pae::AsciiAction action) noexcept {
  switch (action) {
    case pae::AsciiAction::DECODE:
      return message.text_decode ? &*message.text_decode : nullptr;
    case pae::AsciiAction::ENCODE:
      return message.text_encode ? &*message.text_encode : nullptr;
  }
  return nullptr;
}

bool ReferencesAsciiField(const plan::TextActionExecutionPlan* action,
                          std::size_t field_index) noexcept {
  if (action == nullptr) return false;
  for (const auto& segment : action->segments) {
    if (segment.kind == plan::TextSegmentKind::FIELD && segment.field_index == field_index) {
      return true;
    }
  }
  return false;
}

// 防御性核对冻结 ASCII 模板结构；只读查询不解析业务字段，也不交付 Decode 结果。
bool ValidAsciiAction(const plan::TextActionExecutionPlan& action,
                      const plan::MessageExecutionPlan& message) noexcept {
  if (action.segments.empty() || action.min_record_length > action.max_record_length ||
      action.segments.data() == nullptr ||
      message.fields.size() > plan::kDesktopResourceProfileLimits.max_fields_per_message) {
    return false;
  }
  constexpr std::size_t kBitsPerWord = 64U;
  constexpr std::size_t kWordCount =
      (plan::kDesktopResourceProfileLimits.max_fields_per_message + kBitsPerWord - 1U) /
      kBitsPerWord;
  std::array<std::uint64_t, kWordCount> referenced_fields{};
  for (std::size_t ordinal = 0U; ordinal < action.segments.size(); ++ordinal) {
    const auto& segment = action.segments[ordinal];
    if (segment.kind == plan::TextSegmentKind::LITERAL) {
      if (segment.literal.empty() || segment.literal.data() == nullptr ||
          segment.field_index != static_cast<std::size_t>(-1)) {
        return false;
      }
    } else if (segment.kind == plan::TextSegmentKind::FIELD) {
      if (segment.field_index >= message.fields.size() ||
          message.fields[segment.field_index].value_type != plan::ValueType::BYTES ||
          message.fields[segment.field_index].text_min_length >
              message.fields[segment.field_index].text_max_length ||
          !segment.literal.empty()) {
        return false;
      }
      const std::size_t word = segment.field_index / kBitsPerWord;
      const auto mask = std::uint64_t{1U} << (segment.field_index % kBitsPerWord);
      if ((referenced_fields[word] & mask) != 0U) return false;
      referenced_fields[word] |= mask;
    } else {
      return false;
    }
  }
  return true;
}

}  // namespace

// 【文本描述 02】只返回编译阶段冻结的规则；没有执行实际匹配。
// ASCII 查询显式区分 owner/索引/表示/方向错误；成功值是模板事实，不是 Frame 匹配证明。
AsciiActionQueryResult CompiledProtocol::AsciiAction(std::size_t message_index,
                                                     pae::AsciiAction action) const noexcept {
  AsciiActionQueryResult result;
  if (!HasValue()) return result;
  const auto& messages = impl_->state->Artifacts().Plan()->MessageExecutionPlans();
  if (message_index >= messages.size()) {
    result.status = AsciiQueryStatus::INDEX_OUT_OF_RANGE;
    return result;
  }
  if (action != pae::AsciiAction::DECODE && action != pae::AsciiAction::ENCODE) {
    result.status = AsciiQueryStatus::INVALID_SELECTOR;
    return result;
  }
  if (!Message(message_index).has_value()) {
    result.status = AsciiQueryStatus::INTERNAL_CONTRACT_VIOLATION;
    return result;
  }
  if (!IsAsciiMessage(messages[message_index])) {
    result.status = AsciiQueryStatus::REPRESENTATION_NOT_SUPPORTED;
    return result;
  }
  const auto* selected = SelectAsciiAction(messages[message_index], action);
  if (selected == nullptr) {
    result.status = AsciiQueryStatus::ACTION_NOT_AVAILABLE;
    return result;
  }
  if (!ValidAsciiAction(*selected, messages[message_index])) {
    result.status = AsciiQueryStatus::INTERNAL_CONTRACT_VIOLATION;
    return result;
  }
  result.status = AsciiQueryStatus::OK;
  result.value = AsciiActionDescription{message_index,
                                        action,
                                        {selected->min_record_length, selected->max_record_length},
                                        selected->segments.size()};
  return result;
}

// literal 借用冻结字节（可含 NUL）；FIELD 则返回局部及全局索引，二者不是同时有效。
AsciiSegmentQueryResult CompiledProtocol::AsciiSegment(std::size_t message_index,
                                                       pae::AsciiAction action,
                                                       std::size_t ordinal) const noexcept {
  AsciiSegmentQueryResult result;
  const auto selected = AsciiAction(message_index, action);
  result.status = selected.status;
  if (selected.status != AsciiQueryStatus::OK || !selected.value) return result;
  if (ordinal >= selected.value->segment_count) {
    result.status = AsciiQueryStatus::INDEX_OUT_OF_RANGE;
    return result;
  }
  const auto& message = impl_->state->Artifacts().Plan()->MessageExecutionPlans()[message_index];
  const auto& segment = SelectAsciiAction(message, action)->segments[ordinal];
  AsciiSegmentDescription value;
  value.message_index = message_index;
  value.action = action;
  value.ordinal = ordinal;
  if (segment.kind == plan::TextSegmentKind::LITERAL) {
    value.kind = AsciiSegmentKind::LITERAL;
    value.literal = AsciiLiteralView{segment.literal.data(), segment.literal.size()};
  } else if (segment.kind == plan::TextSegmentKind::FIELD) {
    const auto metadata = Message(message_index);
    if (!metadata || segment.field_index >= metadata->field_count ||
        segment.field_index > std::numeric_limits<std::size_t>::max() - metadata->field_begin) {
      result.status = AsciiQueryStatus::INTERNAL_CONTRACT_VIOLATION;
      return result;
    }
    value.kind = AsciiSegmentKind::FIELD;
    value.field_index = segment.field_index;
    value.flat_field_index = metadata->field_begin + segment.field_index;
    if (!Field(*value.flat_field_index).has_value()) {
      result.status = AsciiQueryStatus::INTERNAL_CONTRACT_VIOLATION;
      return result;
    }
  } else {
    result.status = AsciiQueryStatus::INTERNAL_CONTRACT_VIOLATION;
    return result;
  }
  result.status = AsciiQueryStatus::OK;
  result.value = value;
  return result;
}

AsciiFieldQueryResult CompiledProtocol::AsciiField(std::size_t flat_field_index) const noexcept {
  AsciiFieldQueryResult result;
  if (!HasValue()) return result;
  if (flat_field_index >= FieldCount()) {
    result.status = AsciiQueryStatus::INDEX_OUT_OF_RANGE;
    return result;
  }
  const auto metadata = Field(flat_field_index);
  if (!metadata || metadata->message_index >= MessageCount()) {
    result.status = AsciiQueryStatus::INTERNAL_CONTRACT_VIOLATION;
    return result;
  }
  const auto& message =
      impl_->state->Artifacts().Plan()->MessageExecutionPlans()[metadata->message_index];
  if (!IsAsciiMessage(message)) {
    result.status = AsciiQueryStatus::REPRESENTATION_NOT_SUPPORTED;
    return result;
  }
  if (metadata->index_in_message >= message.fields.size() ||
      message.fields[metadata->index_in_message].value_type != plan::ValueType::BYTES) {
    result.status = AsciiQueryStatus::INTERNAL_CONTRACT_VIOLATION;
    return result;
  }
  const auto& field = message.fields[metadata->index_in_message];
  if (field.text_min_length > field.text_max_length ||
      (message.text_decode && !ValidAsciiAction(*message.text_decode, message)) ||
      (message.text_encode && !ValidAsciiAction(*message.text_encode, message))) {
    result.status = AsciiQueryStatus::INTERNAL_CONTRACT_VIOLATION;
    return result;
  }
  const bool decode_reference = ReferencesAsciiField(
      message.text_decode ? &*message.text_decode : nullptr, metadata->index_in_message);
  const bool encode_reference = ReferencesAsciiField(
      message.text_encode ? &*message.text_encode : nullptr, metadata->index_in_message);
  if ((!decode_reference && !encode_reference) || encode_reference != field.text_encode_input) {
    result.status = AsciiQueryStatus::INTERNAL_CONTRACT_VIOLATION;
    return result;
  }
  result.status = AsciiQueryStatus::OK;
  result.value = AsciiFieldDescription{
      flat_field_index,           metadata->message_index,
      metadata->index_in_message, {field.text_min_length, field.text_max_length},
      decode_reference,           encode_reference};
  return result;
}

}  // namespace pae
