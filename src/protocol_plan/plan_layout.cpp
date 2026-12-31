#include "plan_preparation_internal.h"

#include <limits>

namespace pae::protocol_plan::builder_internal {
namespace {
bool AddStringLayout(PlanMemoryLayout& layout, std::string_view value) noexcept {
  return value.empty() || layout.AddArray<char>(value.size(), PlanMemoryCategory::STRING, nullptr);
}
}  // namespace

// 按 Prepared 的实际数量、冻结类型和分配顺序复算；与编译器批准报告及最终 Arena 报告核对。
// Layout 处理 sizeof 乘法/对齐/加法，计费不包含这里的临时 vector/map 或进程 RSS。
bool EstimatePreparedPlanMemory(
    const detail::PlanDraftData& draft,
    const std::vector<detail::PreparedMessageExecutionPlan>& message_execution_plans,
    const std::vector<detail::PreparedPipelineExecutionPlan>& pipeline_execution_plans,
    std::size_t limit_bytes, PlanMemoryReport& output) noexcept {
  PlanMemoryLayout layout{limit_bytes};
  if (!layout.AddArray<PlanBundle>(1U, PlanMemoryCategory::OBJECT) ||
      !AddStringLayout(layout, draft.schema_version) ||
      !AddStringLayout(layout, draft.protocol_id) ||
      !AddStringLayout(layout, draft.protocol_version) ||
      !layout.AddArray<FrozenFramingPlan>(draft.framing_profiles.size(),
                                          PlanMemoryCategory::METADATA_CONTAINER)) {
    return false;
  }
  for (const FramingPlan& framing : draft.framing_profiles) {
    if (!AddStringLayout(layout, framing.id)
        ||
        !layout.AddArray<std::uint8_t>(framing.sync_bytes.size(), PlanMemoryCategory::EXTENSION) ||
        !layout.AddArray<std::size_t>(framing.sync_bytes.size(), PlanMemoryCategory::EXTENSION)
    ) {
      return false;
    }
  }
  if (!layout.AddArray<FrozenPipelinePlan>(draft.pipelines.size(),
                                           PlanMemoryCategory::METADATA_CONTAINER)) {
    return false;
  }
  for (const PipelinePlan& pipeline : draft.pipelines) {
    if (!AddStringLayout(layout, pipeline.id) || !AddStringLayout(layout, pipeline.direction_id) ||
        !layout.AddArray<std::size_t>(pipeline.message_indices.size(),
                                      PlanMemoryCategory::METADATA_CONTAINER)) {
      return false;
    }
  }
  if (!layout.AddArray<FrozenMessagePlan>(draft.messages.size(),
                                          PlanMemoryCategory::METADATA_CONTAINER)) {
    return false;
  }
  for (const MessagePlan& message : draft.messages) {
    if (!AddStringLayout(layout, message.id) || !AddStringLayout(layout, message.direction_id) ||
        !layout.AddArray<FrozenMatcherPlan>(message.matchers.size(),
                                            PlanMemoryCategory::METADATA_CONTAINER)) {
      return false;
    }
    for (const MatcherPlan& matcher : message.matchers) {
      if (!layout.AddArray<std::uint8_t>(matcher.bytes.size(), PlanMemoryCategory::MATCHER)) {
        return false;
      }
    }
    if (!layout.AddArray<FrozenBitContainerPlan>(message.bit_containers.size(),
                                                 PlanMemoryCategory::METADATA_CONTAINER)) {
      return false;
    }
    for (const BitContainerPlan& container : message.bit_containers) {
      if (!AddStringLayout(layout, container.id)) {
        return false;
      }
    }
    if (!layout.AddArray<FrozenFieldPlan>(message.fields.size(),
                                          PlanMemoryCategory::METADATA_CONTAINER)) {
      return false;
    }
    for (const FieldPlan& field : message.fields) {
      if (!AddStringLayout(layout, field.id) ||
          !layout.AddArray<FrozenEnumEntryPlan>(field.enum_entries.size(),
                                                PlanMemoryCategory::METADATA_CONTAINER)) {
        return false;
      }
      for (const EnumEntryPlan& entry : field.enum_entries) {
        if (!AddStringLayout(layout, entry.id)) {
          return false;
        }
      }
    }
  }
  if (!layout.AddArray<LinearConversionDescriptor>(draft.conversions.size(),
                                                   PlanMemoryCategory::EXTENSION)) {
    return false;
  }
  if (!layout.AddArray<MessageExecutionPlan>(message_execution_plans.size(),
                                             PlanMemoryCategory::EXECUTION_DESCRIPTOR)) {
    return false;
  }
  for (const detail::PreparedMessageExecutionPlan& message : message_execution_plans) {
    if (!layout.AddArray<FixedByteExecutionPlan>(message.fixed_bytes.size(),
                                                 PlanMemoryCategory::MATCHER) ||
        !layout.AddArray<BitContainerExecutionPlan>(message.bit_containers.size(),
                                                    PlanMemoryCategory::EXECUTION_DESCRIPTOR) ||
        !layout.AddArray<FieldExecutionPlan>(message.fields.size(),
                                             PlanMemoryCategory::EXECUTION_DESCRIPTOR) ||
        !layout.AddArray<std::uint64_t>(message.enum_raw_values.size(),
                                        PlanMemoryCategory::INDEX) ||
        !layout.AddArray<EnumLookupExecutionPlan>(message.enum_lookup_entries.size(),
                                                  PlanMemoryCategory::INDEX)) {
      return false;
    }
    const auto add_text_action = [&layout](const std::optional<TextActionPlan>& action) {
      if (!action.has_value()) return true;
      if (!layout.AddArray<TextSegmentExecutionPlan>(action->segments.size(),
                                                     PlanMemoryCategory::EXECUTION_DESCRIPTOR)) {
        return false;
      }
      for (const TextSegmentPlan& segment : action->segments) {
        if (!layout.AddArray<std::uint8_t>(segment.literal.size(), PlanMemoryCategory::MATCHER) ||
            !layout.AddArray<std::size_t>(segment.prefix_table.size(),
                                          PlanMemoryCategory::MATCHER)) {
          return false;
        }
      }
      return true;
    };
    if (!add_text_action(message.text_decode) || !add_text_action(message.text_encode)) {
      return false;
    }
  }
  if (!layout.AddArray<PipelineExecutionPlan>(pipeline_execution_plans.size(),
                                              PlanMemoryCategory::EXECUTION_DESCRIPTOR)) {
    return false;
  }
  for (const detail::PreparedPipelineExecutionPlan& pipeline : pipeline_execution_plans) {
    if (!layout.AddArray<std::uint64_t>(pipeline.allowed_message_words.size(),
                                        PlanMemoryCategory::INDEX) ||
        !layout.AddArray<CandidateGroupExecutionPlan>(pipeline.candidate_groups.size(),
                                                      PlanMemoryCategory::EXECUTION_DESCRIPTOR)
        || !layout.AddArray<std::size_t>(pipeline.variable_message_indices.size(),
                                         PlanMemoryCategory::INDEX)
        || !layout.AddArray<std::size_t>(pipeline.text_message_indices.size(),
                                         PlanMemoryCategory::INDEX)
    ) {
      return false;
    }
    for (const detail::PreparedCandidateGroupExecutionPlan& group : pipeline.candidate_groups) {
      if (!layout.AddArray<std::size_t>(group.message_indices.size(), PlanMemoryCategory::INDEX)) {
        return false;
      }
    }
  }
  output = layout.Report();
  return true;
}
}  // namespace pae::protocol_plan::builder_internal
