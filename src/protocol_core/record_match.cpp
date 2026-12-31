#include "record_match_internal.h"

namespace pae::protocol_core::codec_internal {

namespace {
const CandidateGroupExecutionPlan* FindCandidateGroup(const PipelineExecutionPlan& pipeline,
                                                      std::size_t frame_size
                                                          PAE_OPERATION_COUNTS_PARAMETER) noexcept {
  std::size_t first = 0U;
  std::size_t last = pipeline.candidate_groups.size();
  while (first < last) {
    PAE_INCREMENT_OPERATION_COUNT(candidate_group_search_steps);
    const std::size_t middle = first + (last - first) / 2U;
    if (pipeline.candidate_groups[middle].frame_size < frame_size) {
      first = middle + 1U;
    } else {
      last = middle;
    }
  }
  if (first == pipeline.candidate_groups.size() ||
      pipeline.candidate_groups[first].frame_size != frame_size) {
    return nullptr;
  }
  return &pipeline.candidate_groups[first];
}

bool MessageMatches(const MessageExecutionPlan& message,
                    ByteView input PAE_OPERATION_COUNTS_PARAMETER) noexcept {
  if (message.bounded_payload.has_value()) {
    if (input.size < message.bounded_payload->min_frame_length ||
        input.size > message.bounded_payload->max_frame_length) {
      return false;
    }
  } else
      if (input.size != message.frame_size) {
    return false;
  }
  for (const auto& fixed_byte : message.fixed_bytes) {
    PAE_INCREMENT_OPERATION_COUNT(matcher_bytes_compared);
    if (input.data[fixed_byte.offset] != fixed_byte.value) {
      return false;
    }
  }
  return true;
}
bool TextMessageMatches(const MessageExecutionPlan& message, ByteView input) noexcept {
  if (!message.text_decode.has_value()) return false;
  return WalkTextAction(*message.text_decode, message, input, false,
                        [](std::size_t, std::size_t, std::size_t) { return true; }) ==
         TextWalkStatus::MATCH;
}
}  // namespace

std::size_t FindTextLiteral(ByteView input, std::size_t begin, std::size_t maximum_field_length,
                            const protocol_plan::TextSegmentExecutionPlan& literal) noexcept {
  if (literal.literal.empty() || literal.prefix_table.size() != literal.literal.size() ||
      begin > input.size) {
    return kInvalidIndex;
  }
  std::size_t scan_end = input.size;
  if (maximum_field_length <= input.size - begin &&
      literal.literal.size() <= input.size - begin - maximum_field_length) {
    scan_end = begin + maximum_field_length + literal.literal.size();
  }
  std::size_t prefix = 0U;
  for (std::size_t index = begin; index < scan_end; ++index) {
    while (prefix != 0U && input.data[index] != literal.literal[prefix]) {
      prefix = literal.prefix_table[prefix - 1U];
    }
    if (input.data[index] == literal.literal[prefix]) ++prefix;
    if (prefix == literal.literal.size()) return index + 1U - prefix;
  }
  return kInvalidIndex;
}

std::size_t FindFirstAcrossBoundary(
    ByteView value, const protocol_plan::TextSegmentExecutionPlan& literal) noexcept {
  const std::size_t total = value.size + literal.literal.size();
  std::size_t prefix = 0U;
  for (std::size_t index = 0U; index < total; ++index) {
    const std::uint8_t byte =
        index < value.size ? value.data[index] : literal.literal[index - value.size];
    while (prefix != 0U && byte != literal.literal[prefix]) {
      prefix = literal.prefix_table[prefix - 1U];
    }
    if (byte == literal.literal[prefix]) ++prefix;
    if (prefix == literal.literal.size()) return index + 1U - prefix;
  }
  return kInvalidIndex;
}
// 1. 先找同长度的候选组，再检查变长和文本消息，保留多匹配结果。
// 固定长度分组、有界变长和文本候选汇总为结构匹配；不以完整性或枚举语义消歧。
MatchOutcome FindPipelineMatch(const PipelineExecutionPlan& pipeline,
                               const protocol_plan::FrozenArray<MessageExecutionPlan>& messages,
                               ByteView input PAE_OPERATION_COUNTS_PARAMETER) noexcept {
  MatchOutcome outcome;
  const CandidateGroupExecutionPlan* group =
      FindCandidateGroup(pipeline, input.size PAE_OPERATION_COUNTS_ARGUMENT);
  if (group == nullptr) {
    // Schema 0.8 bounded messages are indexed separately because they cover a size interval.
  } else {
    for (const std::size_t message_index : group->message_indices) {
      PAE_INCREMENT_OPERATION_COUNT(candidate_messages_examined);
      if (!MessageMatches(messages[message_index], input PAE_OPERATION_COUNTS_ARGUMENT)) {
        continue;
      }
      ++outcome.match_count;
      if (outcome.match_count == 1U) outcome.message_index = message_index;
    }
  }
  for (const std::size_t message_index : pipeline.variable_message_indices) {
    PAE_INCREMENT_OPERATION_COUNT(candidate_messages_examined);
    if (!MessageMatches(messages[message_index], input PAE_OPERATION_COUNTS_ARGUMENT)) {
      continue;
    }
    ++outcome.match_count;
    if (outcome.match_count == 1U) {
      outcome.message_index = message_index;
    }
  }
  for (const std::size_t message_index : pipeline.text_message_indices) {
    PAE_INCREMENT_OPERATION_COUNT(candidate_messages_examined);
    if (!TextMessageMatches(messages[message_index], input)) continue;
    ++outcome.match_count;
    if (outcome.match_count == 1U) outcome.message_index = message_index;
  }
  return outcome;
}

bool MessageIsAllowed(const PipelineExecutionPlan& pipeline, std::size_t message_index) noexcept {
  const std::size_t word_index = message_index / kPresenceWordBits;
  const auto mask = std::uint64_t{1U} << (message_index % kPresenceWordBits);
  return (pipeline.allowed_message_words[word_index] & mask) != 0U;
}


}  // namespace pae::protocol_core::codec_internal
