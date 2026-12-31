#include "validation_pipeline_internal.h"
#include "budget_internal.h"
#include "compiler_diagnostic_internal.h"
#include "../protocol_plan/plan_memory.h"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <utility>
#include <map>
#include <unordered_set>

namespace pae::config_compiler {

namespace compiler_internal {

bool AddSizeChecked(std::size_t value, std::size_t& total) noexcept {
  if (value > std::numeric_limits<std::size_t>::max() - total) {
    return false;
  }
  total += value;
  return true;
}

void SetPlanMemoryDiagnostic(CompileDiagnostic& diagnostic, std::size_t required_bytes,
                             std::size_t limit_bytes, ResourceProfile profile) {
  SetDiagnostic(diagnostic, CompileStage::RESOURCE_BUDGET, CompileError::RESOURCE_LIMIT_EXCEEDED,
                "", "accounted immutable plan memory exceeds the selected resource profile");
  diagnostic.resource_kind = ResourceKind::PLAN_ACCOUNTED_MEMORY;
  diagnostic.required_bytes = required_bytes;
  diagnostic.limit_bytes = limit_bytes;
  diagnostic.resource_profile = profile;
}

}  // namespace compiler_internal

using namespace compiler_internal;

namespace {

bool CheckResourceCount(std::size_t value, std::size_t limit, std::string pointer,
                        std::string detail, CompileDiagnostic& diagnostic) {
  if (value <= limit) {
    return true;
  }
  return SetDiagnostic(diagnostic, CompileStage::RESOURCE_BUDGET,
                       CompileError::RESOURCE_LIMIT_EXCEEDED, std::move(pointer),
                       std::move(detail));
}

bool AddStringLayout(protocol_plan::PlanMemoryLayout& layout, std::string_view value) noexcept {
  return value.empty() ||
         layout.AddArray<char>(value.size(), protocol_plan::PlanMemoryCategory::STRING);
}

// 根据已验证 IR 和引用，按冻结布局的类别/数量/sizeof/对齐估算不可变 Plan。
// PlanMemoryLayout 检查乘法、加法与对齐；这里的临时 map/set 不属于冻结 Arena 计费。
bool EstimateSchemaPlanMemory(const SchemaIr& schema,
                              const std::vector<ResolvedPipelineIr>& resolved_pipelines,
                              std::size_t limit_bytes, protocol_plan::PlanMemoryReport& output) {
  using namespace protocol_plan;
  PlanMemoryLayout layout{limit_bytes};
  if (!layout.AddArray<PlanBundle>(1U, PlanMemoryCategory::OBJECT) ||
      !AddStringLayout(layout, schema.schema_version) ||
      !AddStringLayout(layout, schema.protocol_id) ||
      !AddStringLayout(layout, schema.protocol_version) ||
      !layout.AddArray<FrozenFramingPlan>(schema.framing_profiles.size(),
                                          PlanMemoryCategory::METADATA_CONTAINER)) {
    return false;
  }
  for (const FramingProfileIr& framing : schema.framing_profiles) {
    if (!AddStringLayout(layout, framing.id)
        ||
        !layout.AddArray<std::uint8_t>(framing.sync_bytes.size(), PlanMemoryCategory::EXTENSION) ||
        !layout.AddArray<std::size_t>(framing.sync_bytes.size(), PlanMemoryCategory::EXTENSION)
    ) {
      return false;
    }
  }
  if (!layout.AddArray<FrozenPipelinePlan>(schema.pipelines.size(),
                                           PlanMemoryCategory::METADATA_CONTAINER)) {
    return false;
  }
  for (std::size_t index = 0U; index < schema.pipelines.size(); ++index) {
    const PipelineIr& pipeline = schema.pipelines[index];
    if (!AddStringLayout(layout, pipeline.id) || !AddStringLayout(layout, pipeline.direction_id) ||
        !layout.AddArray<std::size_t>(resolved_pipelines[index].message_indices.size(),
                                      PlanMemoryCategory::METADATA_CONTAINER)) {
      return false;
    }
  }
  if (!layout.AddArray<FrozenMessagePlan>(schema.messages.size(),
                                          PlanMemoryCategory::METADATA_CONTAINER)) {
    return false;
  }
  for (const MessageIr& message : schema.messages) {
    if (!AddStringLayout(layout, message.id) || !AddStringLayout(layout, message.direction_id) ||
        !layout.AddArray<FrozenMatcherPlan>(message.matcher_clauses.size(),
                                            PlanMemoryCategory::METADATA_CONTAINER)) {
      return false;
    }
    for (const MatcherClauseIr& matcher : message.matcher_clauses) {
      if (!layout.AddArray<std::uint8_t>(matcher.bytes.size(), PlanMemoryCategory::MATCHER)) {
        return false;
      }
    }
    if (!layout.AddArray<FrozenBitContainerPlan>(message.bit_containers.size(),
                                                 PlanMemoryCategory::METADATA_CONTAINER)) {
      return false;
    }
    for (const BitContainerIr& container : message.bit_containers) {
      if (!AddStringLayout(layout, container.id)) {
        return false;
      }
    }
    if (!layout.AddArray<FrozenFieldPlan>(message.fields.size(),
                                          PlanMemoryCategory::METADATA_CONTAINER)) {
      return false;
    }
    for (const FieldIr& field : message.fields) {
      if (!AddStringLayout(layout, field.id) ||
          !layout.AddArray<FrozenEnumEntryPlan>(field.enum_entries.size(),
                                                PlanMemoryCategory::METADATA_CONTAINER)) {
        return false;
      }
      for (const EnumEntryIr& entry : field.enum_entries) {
        if (!AddStringLayout(layout, entry.id)) {
          return false;
        }
      }
    }
  }

  std::size_t conversion_count = 0U;
  for (const MessageIr& message : schema.messages) {
    for (const FieldIr& field : message.fields) {
      if (field.conversion.has_value() && !AddSizeChecked(1U, conversion_count)) {
        return false;
      }
    }
  }
  if (!layout.AddArray<LinearConversionDescriptor>(conversion_count,
                                                   PlanMemoryCategory::EXTENSION)) {
    return false;
  }

  if (!layout.AddArray<MessageExecutionPlan>(schema.messages.size(),
                                             PlanMemoryCategory::EXECUTION_DESCRIPTOR)) {
    return false;
  }
  for (const MessageIr& message : schema.messages) {
    std::unordered_set<std::size_t> fixed_byte_offsets;
    for (const MatcherClauseIr& matcher : message.matcher_clauses) {
      if (matcher.kind != MatcherKind::FIXED_BYTES) {
        continue;
      }
      const std::size_t offset = static_cast<std::size_t>(matcher.byte_offset);
      for (std::size_t byte_index = 0U; byte_index < matcher.bytes.size(); ++byte_index) {
        fixed_byte_offsets.emplace(offset + byte_index);
      }
    }
    std::size_t enum_entry_count = 0U;
    for (const FieldIr& field : message.fields) {
      enum_entry_count += field.enum_entries.size();
    }
    if (!layout.AddArray<FixedByteExecutionPlan>(fixed_byte_offsets.size(),
                                                 PlanMemoryCategory::MATCHER) ||
        !layout.AddArray<BitContainerExecutionPlan>(message.bit_containers.size(),
                                                    PlanMemoryCategory::EXECUTION_DESCRIPTOR) ||
        !layout.AddArray<FieldExecutionPlan>(message.fields.size(),
                                             PlanMemoryCategory::EXECUTION_DESCRIPTOR) ||
        !layout.AddArray<std::uint64_t>(enum_entry_count, PlanMemoryCategory::INDEX) ||
        !layout.AddArray<EnumLookupExecutionPlan>(enum_entry_count, PlanMemoryCategory::INDEX)) {
      return false;
    }
    if (message.ascii_text.has_value()) {
      const auto add_action = [&layout](const std::optional<TextActionIr>& action) {
        if (!action.has_value()) return true;
        if (!layout.AddArray<TextSegmentExecutionPlan>(action->segments.size(),
                                                       PlanMemoryCategory::EXECUTION_DESCRIPTOR)) {
          return false;
        }
        for (const TextSegmentIr& segment : action->segments) {
          if (!layout.AddArray<std::uint8_t>(segment.literal.size(), PlanMemoryCategory::MATCHER) ||
              !layout.AddArray<std::size_t>(segment.literal.size(), PlanMemoryCategory::MATCHER)) {
            return false;
          }
        }
        return true;
      };
      if (!add_action(message.ascii_text->decode) || !add_action(message.ascii_text->encode)) {
        return false;
      }
    }
  }

  if (!layout.AddArray<PipelineExecutionPlan>(schema.pipelines.size(),
                                              PlanMemoryCategory::EXECUTION_DESCRIPTOR)) {
    return false;
  }
  // Pipeline 允许集合按全包消息数分配位图；固定长度候选按长度分组，其他分支单独计索引。
  const std::size_t allowed_word_count =
      schema.messages.size() / 64U + (schema.messages.size() % 64U == 0U ? 0U : 1U);
  for (const ResolvedPipelineIr& pipeline : resolved_pipelines) {
    std::map<std::uint64_t, std::size_t> candidate_groups;
    std::size_t variable_count = 0U;
    std::size_t text_count = 0U;
    for (const std::size_t message_index : pipeline.message_indices) {
      if (schema.messages[message_index].ascii_text.has_value()) {
        if (schema.messages[message_index].ascii_text->decode.has_value()) ++text_count;
        continue;
      }
      if (schema.messages[message_index].bounded_payload.has_value()) {
        ++variable_count;
        continue;
      }
      ++candidate_groups[schema.messages[message_index].frame_length_bytes];
    }
    if (!layout.AddArray<std::uint64_t>(allowed_word_count, PlanMemoryCategory::INDEX) ||
        !layout.AddArray<CandidateGroupExecutionPlan>(candidate_groups.size(),
                                                      PlanMemoryCategory::EXECUTION_DESCRIPTOR)
        || !layout.AddArray<std::size_t>(variable_count, PlanMemoryCategory::INDEX)
        || !layout.AddArray<std::size_t>(text_count, PlanMemoryCategory::INDEX)
    ) {
      return false;
    }
    for (const auto& [frame_length, message_count] : candidate_groups) {
      static_cast<void>(frame_length);
      if (!layout.AddArray<std::size_t>(message_count, PlanMemoryCategory::INDEX)) {
        return false;
      }
    }
  }
  output = layout.Report();
  return true;
}

}  // namespace

ResourceBudgetResult ResourceBudgetValidator::Validate(ValidatedSchemaIr validated) {
  return ValidateImpl(std::move(validated), std::nullopt);
}

ResourceBudgetResult ResourceBudgetValidator::ValidateForTest(ValidatedSchemaIr validated,
                                                              std::size_t plan_memory_limit_bytes) {
  return ValidateImpl(std::move(validated), plan_memory_limit_bytes);
}

// 验证凭证不能由公开标记伪造；移动后再用先拒绝，再检查 profile 的计数及尺寸限制。
// 本阶段批准逻辑 Plan 预算，不承诺临时编译分配、Workspace 或进程 RSS 的总上限。
ResourceBudgetResult ResourceBudgetValidator::ValidateImpl(
    ValidatedSchemaIr validated, std::optional<std::size_t> test_plan_memory_limit_bytes) {
  CompileDiagnostic diagnostic;
  if (validated.payload_ == nullptr) {
    SetDiagnostic(diagnostic, CompileStage::INTERNAL, CompileError::INTERNAL_CONTRACT_VIOLATION, "",
                  "moved-from validated schema capability was reused");
    return ResourceBudgetResult::Failure(std::move(diagnostic));
  }
  const protocol_plan::ResourceProfileLimits* budget =
      protocol_plan::GetResourceProfileLimits(validated.payload_->schema.resource_profile);
  if (budget == nullptr) {
    SetDiagnostic(diagnostic, CompileStage::INTERNAL, CompileError::INTERNAL_CONTRACT_VIOLATION,
                  "/resource_profile", "validated resource profile has no frozen limits");
    return ResourceBudgetResult::Failure(std::move(diagnostic));
  }
  const ResourceRequirements& requirements = validated.payload_->requirements;
  if (requirements.max_frame_bytes > budget->max_frame_bytes) {
    SetDiagnostic(diagnostic, CompileStage::RESOURCE_BUDGET, CompileError::RESOURCE_LIMIT_EXCEEDED,
                  "/messages", "maximum frame length exceeds the selected resource profile");
    return ResourceBudgetResult::Failure(std::move(diagnostic));
  }
  if (requirements.max_stream_frame_bytes > budget->max_frame_bytes ||
      requirements.max_stream_frame_bytes > protocol_plan::kMaxStreamFrameBytesHardLimit) {
    SetDiagnostic(diagnostic, CompileStage::RESOURCE_BUDGET, CompileError::RESOURCE_LIMIT_EXCEEDED,
                  "/framing_profiles", "stream frame length exceeds the selected resource profile");
    return ResourceBudgetResult::Failure(std::move(diagnostic));
  }
  if (requirements.max_sync_bytes > budget->max_sync_bytes ||
      requirements.max_sync_bytes > protocol_plan::kMaxStreamSyncBytesHardLimit) {
    SetDiagnostic(diagnostic, CompileStage::RESOURCE_BUDGET, CompileError::RESOURCE_LIMIT_EXCEEDED,
                  "/framing_profiles", "sync header length exceeds the selected resource profile");
    return ResourceBudgetResult::Failure(std::move(diagnostic));
  }
  if (requirements.max_framing_buffer_bytes > budget->max_session_memory_bytes ||
      requirements.max_framing_buffer_bytes >
          protocol_plan::kMaxStreamSessionMemoryBytesHardLimit) {
    SetDiagnostic(diagnostic, CompileStage::RESOURCE_BUDGET, CompileError::RESOURCE_LIMIT_EXCEEDED,
                  "/framing_profiles", "framing buffer bytes exceed the per-stream memory limit");
    return ResourceBudgetResult::Failure(std::move(diagnostic));
  }
  if (!CheckResourceCount(
          requirements.framing_profile_count, budget->max_framing_profiles, "/framing_profiles",
          "framing profile count exceeds the selected resource profile", diagnostic) ||
      !CheckResourceCount(requirements.pipeline_count, budget->max_pipelines, "/pipelines",
                          "pipeline count exceeds the selected resource profile", diagnostic) ||
      !CheckResourceCount(requirements.message_count, budget->max_messages, "/messages",
                          "message count exceeds the selected resource profile", diagnostic) ||
      !CheckResourceCount(requirements.total_field_count, budget->max_total_fields, "/messages",
                          "total field count exceeds the selected resource profile", diagnostic) ||
      !CheckResourceCount(requirements.total_matcher_count, budget->max_total_matchers, "/messages",
                          "matcher count exceeds the selected resource profile", diagnostic) ||
      !CheckResourceCount(requirements.total_enum_entry_count, budget->max_total_enum_entries,
                          "/messages", "enum entry count exceeds the selected resource profile",
                          diagnostic) ||
      !CheckResourceCount(requirements.total_bit_container_count, budget->max_total_fields,
                          "/messages", "bit container count exceeds the selected resource profile",
                          diagnostic) ||
      !CheckResourceCount(requirements.total_integrity_rule_count, budget->max_messages,
                          "/messages", "integrity rule count exceeds the message count limit",
                          diagnostic)) {
    return ResourceBudgetResult::Failure(std::move(diagnostic));
  }
  const std::size_t max_total_text_segments =
      4U * budget->max_total_fields + 2U * budget->max_messages;
  if (!CheckResourceCount(requirements.total_text_segment_count, max_total_text_segments,
                          "/messages", "text segment count exceeds the derived Plan limit",
                          diagnostic)) {
    return ResourceBudgetResult::Failure(std::move(diagnostic));
  }
  if (!CheckResourceCount(requirements.total_computed_length_count, budget->max_messages,
                          "/messages", "computed length count exceeds the message count limit",
                          diagnostic)) {
    return ResourceBudgetResult::Failure(std::move(diagnostic));
  }
  if (!CheckResourceCount(requirements.total_conversion_count, budget->max_total_fields,
                          "/messages", "conversion count exceeds the total field limit",
                          diagnostic)) {
    return ResourceBudgetResult::Failure(std::move(diagnostic));
  }
  for (const MessageIr& message : validated.payload_->schema.messages) {
    if (!CheckResourceCount(message.fields.size(), budget->max_fields_per_message,
                            ChildPointer(message.origin.json_pointer, "fields"),
                            "field count exceeds the selected resource profile", diagnostic) ||
        !CheckResourceCount(message.matcher_clauses.size(), budget->max_matchers_per_message,
                            ChildPointer(message.origin.json_pointer, "matcher"),
                            "matcher count exceeds the selected resource profile", diagnostic) ||
        !CheckResourceCount(message.bit_containers.size(), budget->max_fields_per_message,
                            ChildPointer(message.origin.json_pointer, "bit_containers"),
                            "bit container count exceeds the selected resource profile",
                            diagnostic)) {
      return ResourceBudgetResult::Failure(std::move(diagnostic));
    }
    for (const FieldIr& field : message.fields) {
      if (!CheckResourceCount(field.enum_entries.size(), budget->max_enum_entries_per_field,
                              ChildPointer(field.origin.json_pointer, "enum_entries"),
                              "enum entry count exceeds the selected resource profile",
                              diagnostic)) {
        return ResourceBudgetResult::Failure(std::move(diagnostic));
      }
    }
    if (message.ascii_text.has_value()) {
      const std::size_t per_action_limit = 2U * budget->max_fields_per_message + 1U;
      if ((message.ascii_text->decode.has_value() &&
           !CheckResourceCount(message.ascii_text->decode->segments.size(), per_action_limit,
                               ChildPointer(message.ascii_text->origin.json_pointer, "decode"),
                               "Decode text segment count exceeds the derived Message limit",
                               diagnostic)) ||
          (message.ascii_text->encode.has_value() &&
           !CheckResourceCount(message.ascii_text->encode->segments.size(), per_action_limit,
                               ChildPointer(message.ascii_text->origin.json_pointer, "encode"),
                               "Encode text segment count exceeds the derived Message limit",
                               diagnostic))) {
        return ResourceBudgetResult::Failure(std::move(diagnostic));
      }
    }
  }
  // 测试可替换 profile 预算，但仍受硬上限约束；先算所需总量，便于失败时报告需求与上限。
  const std::size_t plan_memory_limit =
      (std::min)(test_plan_memory_limit_bytes.value_or(budget->max_plan_memory_bytes),
                 protocol_plan::kV01MaxPlanMemoryHardLimit);
  protocol_plan::PlanMemoryReport plan_memory;
  if (!EstimateSchemaPlanMemory(validated.payload_->schema, validated.payload_->resolved_pipelines,
                                (std::numeric_limits<std::size_t>::max)(), plan_memory)) {
    SetPlanMemoryDiagnostic(diagnostic, (std::numeric_limits<std::size_t>::max)(),
                            plan_memory_limit, validated.payload_->schema.resource_profile);
    return ResourceBudgetResult::Failure(std::move(diagnostic));
  }
  if (plan_memory.accounted_total_bytes > plan_memory_limit) {
    SetPlanMemoryDiagnostic(diagnostic, plan_memory.accounted_total_bytes, plan_memory_limit,
                            validated.payload_->schema.resource_profile);
    return ResourceBudgetResult::Failure(std::move(diagnostic));
  }
  return ResourceBudgetResult::Success(
      BudgetedSchemaIr{std::move(validated), plan_memory, plan_memory_limit});
}

}  // namespace pae::config_compiler
