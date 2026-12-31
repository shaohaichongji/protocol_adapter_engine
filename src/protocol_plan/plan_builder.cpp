#include "plan_builder.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <string_view>
#include <utility>
#include <vector>

#include "plan_preparation_internal.h"

namespace pae::protocol_plan {
namespace {

using builder_internal::Reject;
using builder_internal::ToSize;

PlanBuildResult RejectMemory(PlanBuildError code, std::size_t required_bytes,
                             std::size_t limit_bytes, ResourceProfile profile) noexcept {
  PlanBuildDiagnostic diagnostic;
  diagnostic.code = code;
  diagnostic.required_bytes = required_bytes;
  diagnostic.limit_bytes = limit_bytes;
  diagnostic.resource_profile = profile;
  return PlanBuildResult::Failure(diagnostic);
}

// 复制显式字节长度，不补终止 NUL；输出描述借用 Arena，不能借用将被释放的 Draft 字符串。
bool FreezeString(PlanArena& arena, std::string_view source, FrozenString& output) noexcept {
  if (source.empty()) {
    output = FrozenString{};
    return true;
  }
  char* destination = arena.AllocateArray<char>(source.size(), PlanMemoryCategory::STRING);
  if (destination == nullptr) {
    return false;
  }
  std::memcpy(destination, source.data(), source.size());
  output = FrozenString{destination, source.size()};
  return true;
}

// 先取得对齐存储，再逐元素构造；factory 返回失败时逆序析构已完成元素，不回收 Arena 偏移。
// 成功才 Adopt 整个数组；失败路径的局部嵌套数组和外层 storage 分别承担析构与字节释放。
template <typename T, typename Factory>
bool FreezeObjectArray(PlanArena& arena, std::size_t count, PlanMemoryCategory category,
                       Factory&& factory, FrozenArray<T>& output) {
  if (count == 0U) {
    output = FrozenArray<T>{};
    return true;
  }
  T* destination = arena.AllocateArray<T>(count, category);
  if (destination == nullptr) {
    return false;
  }
  std::size_t constructed = 0U;
  for (; constructed < count; ++constructed) {
    T value;
    if (!factory(constructed, value)) {
      for (std::size_t rollback = constructed; rollback != 0U; --rollback) {
        destination[rollback - 1U].~T();
      }
      return false;
    }
    new (destination + constructed) T(std::move(value));
  }
  output = FrozenArray<T>::Adopt(destination, count);
  return true;
}

template <typename T>
bool FreezePodArray(PlanArena& arena, const std::vector<T>& source, PlanMemoryCategory category,
                    FrozenArray<T>& output) {
  return FreezeObjectArray<T>(
      arena, source.size(), category,
      [&source](std::size_t index, T& value) {
        value = source[index];
        return true;
      },
      output);
}

bool FreezeTextAction(PlanArena& arena, const std::optional<TextActionPlan>& source,
                      std::optional<TextActionExecutionPlan>& output) {
  if (!source.has_value()) {
    output.reset();
    return true;
  }
  TextActionExecutionPlan action;
  if (!ToSize(source->min_record_length, action.min_record_length) ||
      !ToSize(source->max_record_length, action.max_record_length) ||
      !FreezeObjectArray<TextSegmentExecutionPlan>(
          arena, source->segments.size(), PlanMemoryCategory::EXECUTION_DESCRIPTOR,
          [&arena, &source](std::size_t index, TextSegmentExecutionPlan& segment) {
            const TextSegmentPlan& input = source->segments[index];
            segment.kind = input.kind;
            segment.field_index = input.field_index;
            return FreezePodArray(arena, input.literal, PlanMemoryCategory::MATCHER,
                                  segment.literal) &&
                   FreezePodArray(arena, input.prefix_table, PlanMemoryCategory::MATCHER,
                                  segment.prefix_table);
          },
          action.segments)) {
    return false;
  }
  output = std::move(action);
  return true;
}

}  // namespace

BudgetedPlanDraft::BudgetedPlanDraft(std::unique_ptr<detail::PlanDraftData> draft) noexcept
    : draft_(std::move(draft)) {}

BudgetedPlanDraft::BudgetedPlanDraft(BudgetedPlanDraft&& other) noexcept = default;

BudgetedPlanDraft& BudgetedPlanDraft::operator=(BudgetedPlanDraft&& other) noexcept = default;

BudgetedPlanDraft::~BudgetedPlanDraft() = default;

// 接管可变材料，先复核内部不变量与资源需求，再准备执行描述，最后构造冻结存储。
// 正常配置错误应在前级拒绝；这里仍防御内部 Draft 损坏，不把阶段凭证当免检标记。
PlanBuildResult PlanBuilder::FreezeImpl(detail::PlanDraftData draft) {
  // 1. 先验证草稿并生成执行表，失败时直接交回原诊断。
  const ResourceProfileLimits* limits = GetResourceProfileLimits(draft.resource_profile);
  // 重算计数和最大尺寸，并与随 Draft 移交的需求比较，防止批准后的材料与统计脱节。
  ResourceRequirements actual_requirements;
  // Prepared 数组自有临时数据；只有全部消息和 Pipeline 复核成功才进入冻结 Arena。
  ExecutionResourceLayout execution_resource_layout;
  std::vector<detail::PreparedMessageExecutionPlan> message_execution_plans;
  std::vector<detail::PreparedPipelineExecutionPlan> pipeline_execution_plans;
  if (auto failure = builder_internal::ValidateAndPrepare(
          draft, limits, actual_requirements, execution_resource_layout,
          message_execution_plans, pipeline_execution_plans)) {
    return std::move(*failure);
  }

  // 2. 按实际执行表重算布局，与已批准的预算逐项核对。
  // 上游批准 → Prepared 复算 → Arena 实用三份报告分别核对，不能只信任一个总量。
  const std::size_t effective_plan_memory_limit =
      draft.plan_memory_limit_bytes == 0U
          ? (std::min)(limits->max_plan_memory_bytes, kV01MaxPlanMemoryHardLimit)
          : (std::min)(draft.plan_memory_limit_bytes, kV01MaxPlanMemoryHardLimit);
  PlanMemoryReport exact_estimate;
  const std::size_t layout_limit = (std::numeric_limits<std::size_t>::max)();
  if (!builder_internal::EstimatePreparedPlanMemory(
          draft, message_execution_plans, pipeline_execution_plans, layout_limit, exact_estimate)) {
    return RejectMemory(PlanBuildError::PLAN_MEMORY_LIMIT_EXCEEDED,
                        (std::numeric_limits<std::size_t>::max)(), effective_plan_memory_limit,
                        draft.resource_profile);
  }
  if (exact_estimate.accounted_total_bytes > effective_plan_memory_limit) {
    return RejectMemory(PlanBuildError::PLAN_MEMORY_LIMIT_EXCEEDED,
                        exact_estimate.accounted_total_bytes, effective_plan_memory_limit,
                        draft.resource_profile);
  }
  if (!PlanMemoryReportsEqual(draft.approved_plan_memory, exact_estimate)) {
    return RejectMemory(PlanBuildError::PLAN_MEMORY_ESTIMATE_MISMATCH,
                        exact_estimate.accounted_total_bytes,
                        draft.approved_plan_memory.accounted_total_bytes, draft.resource_profile);
  }

  // 3. 在同一块存储中冻结数据，最后核对实际用量再构造 Plan。
  // 一次取得冻结存储块；Arena 在块内按相同布局分配，不逐描述向堆申请内存。
  // storage 早于局部 FrozenArray 构造，失败返回先析构数组再释放其底层字节。
  PlanStorageBlock storage =
      PlanStorageBlock::Allocate(exact_estimate.accounted_total_bytes,
                                 draft.test_fail_at_allocation == 1U, draft.test_memory_probe);
  if (!storage) {
    return Reject(PlanBuildError::ALLOCATION_FAILED);
  }
  PlanArena arena{storage.Data(), storage.Size(), draft.test_fail_at_allocation};
  PlanBundle* plan_storage = arena.AllocateArray<PlanBundle>(1U, PlanMemoryCategory::OBJECT);
  if (plan_storage == nullptr) {
    return Reject(PlanBuildError::ALLOCATION_FAILED);
  }

  FrozenString schema_version;
  FrozenString protocol_id;
  FrozenString protocol_version;
  if (!FreezeString(arena, draft.schema_version, schema_version) ||
      !FreezeString(arena, draft.protocol_id, protocol_id) ||
      !FreezeString(arena, draft.protocol_version, protocol_version)) {
    return Reject(PlanBuildError::ALLOCATION_FAILED);
  }

  FrozenArray<FrozenFramingPlan> frozen_framings;
  if (!FreezeObjectArray<FrozenFramingPlan>(
          arena, draft.framing_profiles.size(), PlanMemoryCategory::METADATA_CONTAINER,
          [&arena, &draft](std::size_t index, FrozenFramingPlan& output) {
            const FramingPlan& source = draft.framing_profiles[index];
            output.input_kind = source.input_kind;
            output.strategy = source.strategy;
            output.frame_length_bytes = source.frame_length_bytes;
            output.length_field_offset = source.length_field_offset;
            output.length_field_width = source.length_field_width;
            output.length_field_byte_order = source.length_field_byte_order;
            output.minimum_frame_length = source.minimum_frame_length;
            output.maximum_frame_length = source.maximum_frame_length;
            return FreezeString(arena, source.id, output.id)
                   && FreezePodArray(arena, source.sync_bytes, PlanMemoryCategory::EXTENSION,
                                     output.sync_bytes) &&
                   FreezePodArray(arena, source.sync_prefix_table, PlanMemoryCategory::EXTENSION,
                                  output.sync_prefix_table)
                ;
          },
          frozen_framings)) {
    return Reject(PlanBuildError::ALLOCATION_FAILED);
  }

  FrozenArray<FrozenPipelinePlan> frozen_pipelines;
  if (!FreezeObjectArray<FrozenPipelinePlan>(
          arena, draft.pipelines.size(), PlanMemoryCategory::METADATA_CONTAINER,
          [&arena, &draft](std::size_t index, FrozenPipelinePlan& output) {
            const PipelinePlan& source = draft.pipelines[index];
            output.framing_profile_index = source.framing_profile_index;
            return FreezeString(arena, source.id, output.id) &&
                   FreezeString(arena, source.direction_id, output.direction_id) &&
                   FreezePodArray(arena, source.message_indices,
                                  PlanMemoryCategory::METADATA_CONTAINER, output.message_indices);
          },
          frozen_pipelines)) {
    return Reject(PlanBuildError::ALLOCATION_FAILED);
  }

  FrozenArray<FrozenMessagePlan> frozen_messages;
  if (!FreezeObjectArray<FrozenMessagePlan>(
          arena, draft.messages.size(), PlanMemoryCategory::METADATA_CONTAINER,
          [&arena, &draft](std::size_t message_index, FrozenMessagePlan& output) {
            const MessagePlan& source = draft.messages[message_index];
            output.frame_length_bytes = source.frame_length_bytes;
            if (source.integrity.has_value()) {
              FrozenIntegrityPlan integrity;
              integrity.algorithm = source.integrity->algorithm;
              integrity.range_offset = source.integrity->range_offset;
              integrity.range_length = source.integrity->range_length;
              integrity.storage_offset = source.integrity->storage_offset;
              integrity.range_ends_at_payload = source.integrity->range_ends_at_payload;
              integrity.storage_at_payload_end = source.integrity->storage_at_payload_end;
              integrity.crc_width = source.integrity->crc_width;
              integrity.crc_polynomial = source.integrity->crc_polynomial;
              integrity.crc_initial_value = source.integrity->crc_initial_value;
              integrity.crc_xor_output = source.integrity->crc_xor_output;
              integrity.crc_reflect_input = source.integrity->crc_reflect_input;
              integrity.crc_reflect_output = source.integrity->crc_reflect_output;
              integrity.storage_byte_order = source.integrity->storage_byte_order;
              output.integrity = integrity;
            }
            output.bounded_payload = source.bounded_payload;
            output.computed_length = source.computed_length;
            if (!FreezeString(arena, source.id, output.id) ||
                !FreezeString(arena, source.direction_id, output.direction_id) ||
                !FreezeObjectArray<FrozenMatcherPlan>(
                    arena, source.matchers.size(), PlanMemoryCategory::METADATA_CONTAINER,
                    [&arena, &source](std::size_t matcher_index, FrozenMatcherPlan& matcher) {
                      const MatcherPlan& matcher_source = source.matchers[matcher_index];
                      matcher.kind = matcher_source.kind;
                      matcher.length_bytes = matcher_source.length_bytes;
                      matcher.byte_offset = matcher_source.byte_offset;
                      return FreezePodArray(arena, matcher_source.bytes,
                                            PlanMemoryCategory::MATCHER, matcher.bytes);
                    },
                    output.matchers) ||
                !FreezeObjectArray<FrozenBitContainerPlan>(
                    arena, source.bit_containers.size(), PlanMemoryCategory::METADATA_CONTAINER,
                    [&arena, &source](std::size_t index, FrozenBitContainerPlan& output_container) {
                      const BitContainerPlan& input = source.bit_containers[index];
                      output_container.byte_offset = input.byte_offset;
                      output_container.byte_width = input.byte_width;
                      output_container.byte_order = input.byte_order;
                      output_container.bit_numbering = input.bit_numbering;
                      output_container.base_value = input.base_value;
                      return FreezeString(arena, input.id, output_container.id);
                    },
                    output.bit_containers)) {
              return false;
            }
            return FreezeObjectArray<FrozenFieldPlan>(
                arena, source.fields.size(), PlanMemoryCategory::METADATA_CONTAINER,
                [&arena, &source](std::size_t field_index, FrozenFieldPlan& field) {
                  const FieldPlan& field_source = source.fields[field_index];
                  field.value_type = field_source.value_type;
                  field.wire_codec = field_source.wire_codec;
                  field.byte_offset = field_source.byte_offset;
                  field.byte_width = field_source.byte_width;
                  field.byte_order = field_source.byte_order;
                  field.encode_source = field_source.encode_source;
                  field.constant_value = field_source.constant_value;
                  field.signed_constant_value = field_source.signed_constant_value;
                  field.conversion_index = field_source.conversion_index;
                  field.unknown_enum_policy = field_source.unknown_enum_policy;
                  field.bit_container_index = field_source.bit_container_index;
                  field.bit_offset = field_source.bit_offset;
                  field.bit_width = field_source.bit_width;
                  field.text_min_length = field_source.text_min_length;
                  field.text_max_length = field_source.text_max_length;
                  field.allowed_ascii_low = field_source.allowed_ascii_low;
                  field.allowed_ascii_high = field_source.allowed_ascii_high;
                  if (!FreezeString(arena, field_source.id, field.id)) {
                    return false;
                  }
                  return FreezeObjectArray<FrozenEnumEntryPlan>(
                      arena, field_source.enum_entries.size(),
                      PlanMemoryCategory::METADATA_CONTAINER,
                      [&arena, &field_source](std::size_t entry_index, FrozenEnumEntryPlan& entry) {
                        entry.raw_value = field_source.enum_entries[entry_index].raw_value;
                        return FreezeString(arena, field_source.enum_entries[entry_index].id,
                                            entry.id);
                      },
                      field.enum_entries);
                },
                output.fields);
          },
          frozen_messages)) {
    return Reject(PlanBuildError::ALLOCATION_FAILED);
  }

  FrozenArray<LinearConversionDescriptor> frozen_conversions;
  if (!FreezePodArray(arena, draft.conversions, PlanMemoryCategory::EXTENSION,
                      frozen_conversions)) {
    return Reject(PlanBuildError::ALLOCATION_FAILED);
  }

  FrozenArray<MessageExecutionPlan> frozen_message_execution;
  if (!FreezeObjectArray<MessageExecutionPlan>(
          arena, message_execution_plans.size(), PlanMemoryCategory::EXECUTION_DESCRIPTOR,
          [&arena, &message_execution_plans](std::size_t index, MessageExecutionPlan& output) {
            const detail::PreparedMessageExecutionPlan& source = message_execution_plans[index];
            output.frame_size = source.frame_size;
            output.required_input_count = source.required_input_count;
            output.integrity = source.integrity;
            output.bounded_payload = source.bounded_payload;
            output.computed_length = source.computed_length;
            if (!FreezePodArray(arena, source.fixed_bytes, PlanMemoryCategory::MATCHER,
                                output.fixed_bytes) ||
                !FreezePodArray(arena, source.bit_containers,
                                PlanMemoryCategory::EXECUTION_DESCRIPTOR, output.bit_containers) ||
                !FreezePodArray(arena, source.fields, PlanMemoryCategory::EXECUTION_DESCRIPTOR,
                                output.fields) ||
                !FreezePodArray(arena, source.enum_raw_values, PlanMemoryCategory::INDEX,
                                output.enum_raw_values) ||
                !FreezePodArray(arena, source.enum_lookup_entries, PlanMemoryCategory::INDEX,
                                output.enum_lookup_entries)) {
              return false;
            }
            output.text_decode_field_count = source.text_decode_field_count;
            return FreezeTextAction(arena, source.text_decode, output.text_decode) &&
                   FreezeTextAction(arena, source.text_encode, output.text_encode);
          },
          frozen_message_execution)) {
    return Reject(PlanBuildError::ALLOCATION_FAILED);
  }

  FrozenArray<PipelineExecutionPlan> frozen_pipeline_execution;
  if (!FreezeObjectArray<PipelineExecutionPlan>(
          arena, pipeline_execution_plans.size(), PlanMemoryCategory::EXECUTION_DESCRIPTOR,
          [&arena, &pipeline_execution_plans](std::size_t index, PipelineExecutionPlan& output) {
            const detail::PreparedPipelineExecutionPlan& source = pipeline_execution_plans[index];
            output.framing_profile_index = source.framing_profile_index;
            if (!FreezePodArray(arena, source.allowed_message_words, PlanMemoryCategory::INDEX,
                                output.allowed_message_words)) {
              return false;
            }
            if (!FreezePodArray(arena, source.variable_message_indices, PlanMemoryCategory::INDEX,
                                output.variable_message_indices)) {
              return false;
            }
            if (!FreezePodArray(arena, source.text_message_indices, PlanMemoryCategory::INDEX,
                                output.text_message_indices)) {
              return false;
            }
            return FreezeObjectArray<CandidateGroupExecutionPlan>(
                arena, source.candidate_groups.size(), PlanMemoryCategory::EXECUTION_DESCRIPTOR,
                [&arena, &source](std::size_t group_index, CandidateGroupExecutionPlan& group) {
                  group.frame_size = source.candidate_groups[group_index].frame_size;
                  return FreezePodArray(arena, source.candidate_groups[group_index].message_indices,
                                        PlanMemoryCategory::INDEX, group.message_indices);
                },
                output.candidate_groups);
          },
          frozen_pipeline_execution)) {
    return Reject(PlanBuildError::ALLOCATION_FAILED);
  }

  // 最后确认实际类别/对齐/分配计数和块尺寸；核对前没有构造或发布 PlanBundle。
  const PlanMemoryReport final_report = arena.Report();
  if (!PlanMemoryReportsEqual(exact_estimate, final_report) ||
      final_report.accounted_total_bytes != storage.Size()) {
    return RejectMemory(PlanBuildError::PLAN_MEMORY_ESTIMATE_MISMATCH,
                        final_report.accounted_total_bytes, exact_estimate.accounted_total_bytes,
                        draft.resource_profile);
  }
  // placement 构造不再分配；数组责任移入 Bundle，owner 同时接管块和 Bundle 地址。
  PlanBundle* plan = new (plan_storage) PlanBundle(
      schema_version, protocol_id, protocol_version, draft.resource_profile, actual_requirements,
      std::move(frozen_framings), std::move(frozen_pipelines), std::move(frozen_messages),
      std::move(frozen_conversions),
      execution_resource_layout, std::move(frozen_message_execution),
      std::move(frozen_pipeline_execution), final_report);
  return PlanBuildResult::Success(PlanOwner{std::move(storage), plan});
}

PlanBuildResult PlanBuilder::Freeze(BudgetedPlanDraft draft) noexcept {
  // 空凭证失败关闭；消费一次原始材料，内部构造异常由此统一转换为无部分 Plan 的失败。
  try {
    if (draft.draft_ == nullptr) {
      return Reject(PlanBuildError::INTERNAL_ERROR);
    }
    std::unique_ptr<detail::PlanDraftData> raw_draft = std::move(draft.draft_);
    return FreezeImpl(std::move(*raw_draft));
  } catch (const std::bad_alloc&) {
    return Reject(PlanBuildError::ALLOCATION_FAILED);
  } catch (...) {
    return Reject(PlanBuildError::INTERNAL_ERROR);
  }
}

}  // namespace pae::protocol_plan
