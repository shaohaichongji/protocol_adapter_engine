#pragma once

#include "record_bytes_internal.h"
#include "record_counts_internal.h"

namespace pae::protocol_core::codec_internal {

using protocol_plan::CandidateGroupExecutionPlan;
using protocol_plan::MessageExecutionPlan;
using protocol_plan::PipelineExecutionPlan;

struct MatchOutcome {
  std::size_t match_count = 0U;
  std::size_t message_index = kInvalidIndex;
};

enum class TextWalkStatus {
  MATCH,
  NO_MATCH,
  INVALID_CHARACTER,
  INVALID_PLAN,
};

std::size_t FindTextLiteral(ByteView input, std::size_t begin, std::size_t maximum_field_length,
                            const protocol_plan::TextSegmentExecutionPlan& literal) noexcept;

template <typename Visitor>
TextWalkStatus WalkTextAction(const protocol_plan::TextActionExecutionPlan& action,
                              const MessageExecutionPlan& message, ByteView input,
                              bool validate_characters, Visitor&& visitor) noexcept {
  if (input.size < action.min_record_length || input.size > action.max_record_length ||
      action.segments.empty()) {
    return TextWalkStatus::NO_MATCH;
  }
  std::size_t cursor = 0U;
  for (std::size_t segment_index = 0U; segment_index < action.segments.size(); ++segment_index) {
    const auto& segment = action.segments[segment_index];
    if (segment.kind == protocol_plan::TextSegmentKind::LITERAL) {
      if (segment.literal.empty() || segment.literal.size() > input.size - cursor) {
        return TextWalkStatus::NO_MATCH;
      }
      for (std::size_t index = 0U; index < segment.literal.size(); ++index) {
        if (input.data[cursor + index] != segment.literal[index]) return TextWalkStatus::NO_MATCH;
      }
      cursor += segment.literal.size();
      continue;
    }
    if (segment.kind != protocol_plan::TextSegmentKind::FIELD ||
        segment.field_index >= message.fields.size()) {
      return TextWalkStatus::INVALID_PLAN;
    }
    const FieldExecutionPlan& field = message.fields[segment.field_index];
    std::size_t length = 0U;
    if (field.text_min_length == field.text_max_length) {
      length = field.text_min_length;
      if (length > input.size - cursor) return TextWalkStatus::NO_MATCH;
    } else if (segment_index + 1U == action.segments.size()) {
      length = input.size - cursor;
    } else {
      const auto& terminator = action.segments[segment_index + 1U];
      if (terminator.kind != protocol_plan::TextSegmentKind::LITERAL) {
        return TextWalkStatus::INVALID_PLAN;
      }
      const std::size_t found = FindTextLiteral(input, cursor, field.text_max_length, terminator);
      if (found == kInvalidIndex) return TextWalkStatus::NO_MATCH;
      length = found - cursor;
    }
    if (length < field.text_min_length || length > field.text_max_length) {
      return TextWalkStatus::NO_MATCH;
    }
    if (validate_characters) {
      for (std::size_t index = 0U; index < length; ++index) {
        if (!IsAllowedAscii(field, input.data[cursor + index])) {
          return TextWalkStatus::INVALID_CHARACTER;
        }
      }
    }
    if (!visitor(segment.field_index, cursor, length)) return TextWalkStatus::INVALID_PLAN;
    cursor += length;
  }
  return cursor == input.size ? TextWalkStatus::MATCH : TextWalkStatus::NO_MATCH;
}

std::size_t FindFirstAcrossBoundary(
    ByteView value, const protocol_plan::TextSegmentExecutionPlan& literal) noexcept;

MatchOutcome FindPipelineMatch(const PipelineExecutionPlan& pipeline,
                               const protocol_plan::FrozenArray<MessageExecutionPlan>& messages,
                               ByteView input PAE_OPERATION_COUNTS_PARAMETER) noexcept;

bool MessageIsAllowed(const PipelineExecutionPlan& pipeline, std::size_t message_index) noexcept;

}  // namespace pae::protocol_core::codec_internal
