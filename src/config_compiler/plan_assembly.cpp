#include "validation_pipeline_internal.h"
#include "budget_internal.h"
#include "../protocol_plan/decimal_conversion_internal.h"
#include "../protocol_plan/plan_builder.h"
#include "../protocol_plan/plan_bundle.h"
#include "../protocol_plan/plan_draft_internal.h"
#include "../protocol_plan/plan_memory.h"
#include <utility>

namespace pae::config_compiler {

using compiler_internal::SetPlanMemoryDiagnostic;

// 4. 只有预算通过的配置才能装配为草稿，冻结成功后才交给调用方。
PlanDraftAssemblyResult PlanDraftAssembler::Assemble(BudgetedSchemaIr budgeted) {
  // 消费预算凭证中的自有 IR 和解析引用；这里只组装可变 Draft，不发布执行 Plan。
  if (budgeted.validated_ == nullptr || budgeted.validated_->payload_ == nullptr) {
    return PlanDraftAssemblyResult::Failure(
        CompileDiagnostic{CompileStage::INTERNAL, CompileError::INTERNAL_CONTRACT_VIOLATION, "",
                          std::nullopt, "moved-from budgeted schema capability was reused"});
  }
  SchemaIr& schema = budgeted.validated_->payload_->schema;
  std::vector<FramingPlan> framing_plans;
  framing_plans.reserve(schema.framing_profiles.size());
  for (const FramingProfileIr& framing : schema.framing_profiles) {
    FramingPlan plan;
    plan.id = framing.id;
    plan.input_kind = framing.input_kind;
    plan.strategy = framing.strategy;
    plan.frame_length_bytes = framing.frame_length_bytes;
    plan.sync_bytes = framing.sync_bytes;
    // 编译期构造同步字节的前缀表，Builder 还会复核内容，运行时不再解释配置字符串。
    plan.sync_prefix_table.resize(plan.sync_bytes.size(), 0U);
    for (std::size_t index = 1U, prefix = 0U; index < plan.sync_bytes.size(); ++index) {
      while (prefix != 0U && plan.sync_bytes[index] != plan.sync_bytes[prefix]) {
        prefix = plan.sync_prefix_table[prefix - 1U];
      }
      if (plan.sync_bytes[index] == plan.sync_bytes[prefix]) {
        ++prefix;
      }
      plan.sync_prefix_table[index] = prefix;
    }
    plan.length_field_offset = framing.length_field_offset;
    plan.length_field_width = framing.length_field_width;
    plan.length_field_byte_order = framing.length_field_byte_order;
    plan.minimum_frame_length = framing.minimum_frame_length;
    plan.maximum_frame_length = framing.maximum_frame_length;
    framing_plans.push_back(std::move(plan));
  }

  std::vector<PipelinePlan> pipeline_plans;
  pipeline_plans.reserve(schema.pipelines.size());
  for (std::size_t index = 0U; index < schema.pipelines.size(); ++index) {
    const PipelineIr& pipeline = schema.pipelines[index];
    ResolvedPipelineIr& resolved = budgeted.validated_->payload_->resolved_pipelines[index];
    pipeline_plans.push_back(PipelinePlan{pipeline.id, pipeline.direction_id,
                                          resolved.framing_profile_index,
                                          std::move(resolved.message_indices)});
  }

  std::vector<MessagePlan> message_plans;
  std::vector<protocol_plan::LinearConversionDescriptor> conversion_plans;
  conversion_plans.reserve(budgeted.validated_->payload_->requirements.total_conversion_count);
  message_plans.reserve(schema.messages.size());
  for (MessageIr& message : schema.messages) {
    MessagePlan message_plan;
    message_plan.id = std::move(message.id);
    message_plan.direction_id = std::move(message.direction_id);
    message_plan.frame_length_bytes = message.frame_length_bytes;
    if (message.ascii_text.has_value()) {
      protocol_plan::AsciiTextPlan text_plan;
      const auto build_action =
          [](std::optional<TextActionIr>& source) -> std::optional<protocol_plan::TextActionPlan> {
        if (!source.has_value()) return std::nullopt;
        protocol_plan::TextActionPlan action;
        action.min_record_length = source->min_record_length;
        action.max_record_length = source->max_record_length;
        action.segments.reserve(source->segments.size());
        for (TextSegmentIr& segment : source->segments) {
          protocol_plan::TextSegmentPlan output;
          output.kind = segment.kind;
          output.literal = std::move(segment.literal);
          output.field_index = segment.field_index;
          // literal 字节移交到 Draft 后生成前缀表；缺省方向仍保持 nullopt。
          output.prefix_table.resize(output.literal.size(), 0U);
          for (std::size_t index = 1U, prefix = 0U; index < output.literal.size(); ++index) {
            while (prefix != 0U && output.literal[index] != output.literal[prefix]) {
              prefix = output.prefix_table[prefix - 1U];
            }
            if (output.literal[index] == output.literal[prefix]) ++prefix;
            output.prefix_table[index] = prefix;
          }
          action.segments.push_back(std::move(output));
        }
        return action;
      };
      text_plan.decode = build_action(message.ascii_text->decode);
      text_plan.encode = build_action(message.ascii_text->encode);
      message_plan.ascii_text = std::move(text_plan);
    }
    message_plan.matchers.reserve(message.matcher_clauses.size());
    for (MatcherClauseIr& matcher : message.matcher_clauses) {
      message_plan.matchers.push_back(MatcherPlan{matcher.kind, matcher.length_bytes,
                                                  matcher.byte_offset, std::move(matcher.bytes)});
    }
    message_plan.bit_containers.reserve(message.bit_containers.size());
    for (BitContainerIr& container : message.bit_containers) {
      message_plan.bit_containers.push_back(protocol_plan::BitContainerPlan{
          std::move(container.id), container.byte_offset, container.byte_width,
          container.byte_order, container.bit_numbering, container.base_value});
    }
    if (message.integrity.has_value()) {
      protocol_plan::IntegrityPlan integrity;
      integrity.algorithm = message.integrity->algorithm;
      integrity.range_offset = message.integrity->range_offset;
      integrity.range_length = message.integrity->range_length;
      integrity.storage_offset = message.integrity->storage_offset;
      integrity.range_ends_at_payload = message.integrity->range_ends_at_payload;
      integrity.storage_at_payload_end = message.integrity->storage_at_payload_end;
      integrity.crc_width = message.integrity->crc_width;
      integrity.crc_polynomial = message.integrity->crc_polynomial;
      integrity.crc_initial_value = message.integrity->crc_initial_value;
      integrity.crc_xor_output = message.integrity->crc_xor_output;
      integrity.crc_reflect_input = message.integrity->crc_reflect_input;
      integrity.crc_reflect_output = message.integrity->crc_reflect_output;
      integrity.storage_byte_order = message.integrity->storage_byte_order;
      message_plan.integrity = integrity;
    }
    if (message.bounded_payload.has_value()) {
      message_plan.bounded_payload = protocol_plan::BoundedPayloadPlan{
          message.bounded_payload->payload_field_index, message.bounded_payload->header_length,
          message.bounded_payload->min_payload_length,  message.bounded_payload->max_payload_length,
          message.bounded_payload->trailer_length,      message.bounded_payload->min_frame_length,
          message.bounded_payload->max_frame_length};
    }
    for (std::size_t field_index = 0U; field_index < message.fields.size(); ++field_index) {
      const FieldIr& field = message.fields[field_index];
      if (!field.computed_length.has_value()) {
        continue;
      }
      const ComputedLengthIr& computed = *field.computed_length;
      protocol_plan::ComputedLengthPlan descriptor;
      descriptor.field_index = field_index;
      descriptor.storage_offset = field.wire.byte_offset;
      descriptor.storage_width = field.wire.byte_width;
      descriptor.byte_order = field.wire.byte_order;
      descriptor.scope = computed.scope;
      descriptor.range_offset = computed.range_offset;
      descriptor.range_length = computed.range_length;
      descriptor.expected_value = computed.scope == ComputedLengthScope::FRAME
                                      ? message.frame_length_bytes
                                  : computed.scope == ComputedLengthScope::PAYLOAD
                                      ? message.bounded_payload->max_payload_length
                                      : computed.range_length;
      message_plan.computed_length = descriptor;
      break;
    }
    message_plan.fields.reserve(message.fields.size());
    for (FieldIr& field : message.fields) {
      FieldPlan field_plan;
      field_plan.id = std::move(field.id);
      field_plan.value_type = field.value_type;
      field_plan.wire_codec = field.wire.codec;
      field_plan.byte_offset = field.wire.byte_offset;
      field_plan.byte_width = field.wire.byte_width;
      field_plan.byte_order = field.wire.byte_order;
      field_plan.encode_source = field.encode.source;
      field_plan.constant_value = field.encode.constant_value;
      field_plan.signed_constant_value = field.encode.signed_constant_value;
      field_plan.unknown_enum_policy = field.unknown_enum_policy;
      field_plan.enum_entries.reserve(field.enum_entries.size());
      field_plan.bit_container_index = field.wire.bit_container_index;
      field_plan.bit_offset = field.wire.bit_offset;
      field_plan.bit_width = field.wire.bit_width;
      field_plan.text_min_length = field.wire.text_min_length;
      field_plan.text_max_length = field.wire.text_max_length;
      field_plan.allowed_ascii_low = field.wire.allowed_ascii_low;
      field_plan.allowed_ascii_high = field.wire.allowed_ascii_high;
      if (field.conversion.has_value()) {
        field_plan.conversion_index = conversion_plans.size();
        conversion_plans.push_back(field.conversion->derived);
      }
      for (EnumEntryIr& entry : field.enum_entries) {
        field_plan.enum_entries.push_back(EnumEntryPlan{std::move(entry.id), entry.raw_value});
      }
      message_plan.fields.push_back(std::move(field_plan));
    }
    message_plans.push_back(std::move(message_plan));
  }

  // 拷贝/移动后的材料与需求、批准报告一起封装；BudgetedSchemaIr 在此消费后不可重复使用。
  auto draft = std::make_unique<protocol_plan::detail::PlanDraftData>();
  draft->schema_version = std::move(schema.schema_version);
  draft->protocol_id = std::move(schema.protocol_id);
  draft->protocol_version = std::move(schema.protocol_version);
  draft->resource_profile = schema.resource_profile;
  draft->resource_requirements = budgeted.validated_->payload_->requirements;
  draft->framing_profiles = std::move(framing_plans);
  draft->pipelines = std::move(pipeline_plans);
  draft->messages = std::move(message_plans);
  draft->conversions = std::move(conversion_plans);
  draft->approved_plan_memory = budgeted.plan_memory_;
  draft->plan_memory_limit_bytes = budgeted.plan_memory_limit_bytes_;
  return PlanDraftAssemblyResult::Success(protocol_plan::BudgetedPlanDraft{std::move(draft)});
}

CompileResult FreezeBudgetedPlanDraft(protocol_plan::BudgetedPlanDraft draft) {
  // 成功移交完整 owner；Builder 防御诊断在编译边界映射，不再冒充原配置的领域错误。
  // 分配失败、Plan 预算超限和估算不一致各自保留现有映射，其余是内部构造契约违规。
  protocol_plan::PlanBuildResult frozen = protocol_plan::PlanBuilder::Freeze(std::move(draft));
  if (frozen.Succeeded()) {
    return CompileResult::Success(std::move(frozen).TakePlan());
  }
  if (frozen.Diagnostic() != nullptr &&
      frozen.Diagnostic()->code == protocol_plan::PlanBuildError::ALLOCATION_FAILED) {
    return CompileResult::Failure(
        CompileDiagnostic{CompileStage::INTERNAL, CompileError::COMPILER_ALLOCATION_FAILED, "",
                          std::nullopt, "memory allocation failed while freezing the plan"});
  }
  if (frozen.Diagnostic() != nullptr &&
      frozen.Diagnostic()->code == protocol_plan::PlanBuildError::PLAN_MEMORY_LIMIT_EXCEEDED) {
    CompileDiagnostic diagnostic;
    SetPlanMemoryDiagnostic(diagnostic, frozen.Diagnostic()->required_bytes,
                            frozen.Diagnostic()->limit_bytes,
                            frozen.Diagnostic()->resource_profile);
    return CompileResult::Failure(std::move(diagnostic));
  }
  if (frozen.Diagnostic() != nullptr &&
      frozen.Diagnostic()->code == protocol_plan::PlanBuildError::PLAN_MEMORY_ESTIMATE_MISMATCH) {
    return CompileResult::Failure(
        CompileDiagnostic{CompileStage::PLAN_BUILD, CompileError::INTERNAL_CONTRACT_VIOLATION, "",
                          std::nullopt, "approved and constructed plan memory reports differ"});
  }
  return CompileResult::Failure(CompileDiagnostic{
      CompileStage::PLAN_BUILD, CompileError::INTERNAL_CONTRACT_VIOLATION, "", std::nullopt,
      "validated configuration violated the frozen plan construction contract"});
}

}  // namespace pae::config_compiler
