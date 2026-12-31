#include "complete_record_codec.h"

// 完整记录热路径：使用冻结索引/掩码执行匹配、准入、写入和复核，不逐帧解释 JSON。
// Workspace 在调用前准备；本文件不承担流式接收、设备生命周期或业务成功判定。
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>

#include "record_bytes_internal.h"
#include "record_fields_internal.h"
#include "record_integrity_internal.h"
#include "record_match_internal.h"

namespace pae::protocol_core {
using namespace codec_internal;
namespace {
#if defined(PAE_ENABLE_OPERATION_COUNTERS)
std::atomic<bool> g_corrupt_integrity_storage_before_final_review{false};
std::atomic<bool> g_corrupt_ascii_before_final_review{false};
std::atomic<bool> g_corrupt_computed_length_before_final_review{false};
std::atomic<bool> g_corrupt_decimal_field_before_final_review{false};
#endif

}  // namespace

bool internal::SupportsCompleteRecordSchema(std::string_view schema_version) noexcept {
  // 编译开关同时约束可执行代际；没有启用的描述不能被当作兼容版本静默执行。
  if (schema_version == "0.1" || schema_version == "0.2" || schema_version == "0.3" ||
      schema_version == "0.4") {
    return true;
  }
  if (schema_version == "0.5") return true;
  if (schema_version == "0.6") return true;
  if (schema_version == "0.7") return true;
  if (schema_version == "0.8") return true;
  if (schema_version == "0.9") return true;
  if (schema_version == "0.10") return true;
  if (schema_version == "0.11") return true;
  return false;
}

internal::StructuralMatchResult internal::MatchCompleteRecordStructure(const PlanBundle& plan,
                                                                       std::size_t pipeline_index,
                                                                       ByteView input) noexcept {
  StructuralMatchResult result;
  if (!SupportsCompleteRecordSchema(plan.SchemaVersion())) {
    result.status = CodecStatus::INVALID_PLAN;
    return result;
  }
  if (input.data == nullptr && input.size != 0U) {
    return result;
  }
  const auto& pipelines = plan.PipelineExecutionPlans();
  if (pipeline_index >= pipelines.size()) {
    return result;
  }
#if defined(PAE_ENABLE_OPERATION_COUNTERS)
  CodecOperationCounts counts;
#endif
  // 与 Decode 复用结构 Matcher，不占用 Workspace、不校验完整性、不交付业务字段。
  const MatchOutcome match = FindPipelineMatch(
      pipelines[pipeline_index], plan.MessageExecutionPlans(), input PAE_OPERATION_COUNTS_ARGUMENT);
  if (match.match_count == 0U) {
    result.status = CodecStatus::UNKNOWN_MESSAGE;
  } else if (match.match_count != 1U) {
    result.status = CodecStatus::AMBIGUOUS_MESSAGE;
  } else {
    result.status = CodecStatus::OK;
    result.message_index = match.message_index;
  }
  return result;
}

// RAII 只释放自己取得的占用，忙调用不清除他人的标记；它不保护外部 Buffer 的寿命。
class ExecutionWorkspaceLease final {
 public:
  explicit ExecutionWorkspaceLease(ExecutionWorkspace& workspace) noexcept
      : workspace_(workspace),
        acquired_(!workspace_.in_use_.test_and_set(std::memory_order_acquire)) {}

  ExecutionWorkspaceLease(const ExecutionWorkspaceLease&) = delete;
  ExecutionWorkspaceLease& operator=(const ExecutionWorkspaceLease&) = delete;

  ~ExecutionWorkspaceLease() {
    if (acquired_) {
      workspace_.in_use_.clear(std::memory_order_release);
    }
  }

  [[nodiscard]] bool Acquired() const noexcept { return acquired_; }

 private:
  ExecutionWorkspace& workspace_;
  bool acquired_ = false;
};

// 构造阶段按布局分配工作槽，Plan 仅被借用且必须保持原地址并覆盖 Workspace 寿命。
ExecutionWorkspace::ExecutionWorkspace(const PlanBundle& plan)
    : plan_scope_(&plan),
      max_values_per_call_(plan.GetExecutionResourceLayout().max_fields_per_message),
      encode_value_indices_(plan.GetExecutionResourceLayout().encode_value_index_count,
                            kInvalidIndex),
      encode_present_words_(plan.GetExecutionResourceLayout().encode_presence_word_count,
                            std::uint64_t{0U}),
      bit_container_values_(plan.GetExecutionResourceLayout().bit_container_value_count,
                            std::uint64_t{0U})
      ,
      decode_decimal_coefficients_(plan.GetExecutionResourceLayout().conversion_value_count, 0),
      decode_decimal_scales_(plan.GetExecutionResourceLayout().conversion_value_count, 0),
      raw_integer_bits_(plan.GetExecutionResourceLayout().conversion_value_count, 0U),
      raw_integer_kinds_(plan.GetExecutionResourceLayout().conversion_value_count,
                         ValueType::UINT64),
      raw_integer_field_indices_(plan.GetExecutionResourceLayout().conversion_value_count,
                                 kInvalidIndex),
      encode_conversion_raw_values_(plan.GetExecutionResourceLayout().conversion_value_count, 0U)
{
}

CodecOperationCounts ExecutionWorkspace::LastOperationCounts() const noexcept {
#if defined(PAE_ENABLE_OPERATION_COUNTERS)
  return operation_counts_;
#else
  return CodecOperationCounts{};
#endif
}

std::size_t ExecutionWorkspace::LastRawIntegerCount() const noexcept {
  return raw_integer_count_;
}

bool ExecutionWorkspace::GetLastRawInteger(std::size_t index,
                                           RawIntegerValue& output) const noexcept {
  if (index >= raw_integer_count_) return false;
  const std::size_t field_index = raw_integer_field_indices_[index];
  if (raw_integer_kinds_[index] != ValueType::UINT64 &&
      raw_integer_kinds_[index] != ValueType::INT64) {
    return false;
  }
  output = RawIntegerValue{};
  output.field = FieldRef{plan_scope_, raw_integer_message_index_, field_index};
  output.kind = raw_integer_kinds_[index] == ValueType::INT64 ? RawIntegerKind::INT64
                                                              : RawIntegerKind::UINT64;
  if (output.kind == RawIntegerKind::UINT64) {
    output.uint64_value = raw_integer_bits_[index];
  } else {
    const std::size_t width =
        plan_scope_->MessageExecutionPlans()[raw_integer_message_index_].fields[field_index].width;
    InterpretSigned(raw_integer_bits_[index], width, output.int64_value);
  }
  return true;
}

DecodeResult DecodeCompleteRecord(const PlanBundle& plan, ExecutionWorkspace& workspace,
                                  std::size_t pipeline_index, ByteView input,
                                  DecodedFieldSlot* field_slots,
                                  std::size_t field_slot_capacity) noexcept {
  // 1. 独占工作区后再选消息，避免并发调用改写同一份结果。
  DecodeResult result;
  ExecutionWorkspaceLease lease(workspace);
  if (!lease.Acquired()) {
    result.status = CodecStatus::WORKSPACE_BUSY;
    return result;
  }
  workspace.raw_integer_count_ = 0U;
  workspace.raw_integer_message_index_ = kInvalidIndex;
#if defined(PAE_ENABLE_OPERATION_COUNTERS)
  workspace.operation_counts_ = CodecOperationCounts{};
  CodecOperationCounts& counts = workspace.operation_counts_;
#endif
  if (workspace.plan_scope_ != &plan) {
    result.status = CodecStatus::WORKSPACE_PLAN_MISMATCH;
    return result;
  }
  if (!internal::SupportsCompleteRecordSchema(plan.SchemaVersion())) {
    result.status = CodecStatus::INVALID_PLAN;
    return result;
  }
  if ((input.data == nullptr && input.size != 0U) ||
      (field_slots == nullptr && field_slot_capacity != 0U)) {
    return result;
  }

  const auto& pipelines = plan.PipelineExecutionPlans();
  if (pipeline_index >= pipelines.size()) {
    return result;
  }
  const PipelineExecutionPlan& pipeline = pipelines[pipeline_index];
  const auto& messages = plan.MessageExecutionPlans();
  if ((plan.SchemaVersion() == "0.10"
       || plan.SchemaVersion() == "0.11"
       ) &&
      pipeline.text_message_indices.empty()) {
    result.status = CodecStatus::OPERATION_NOT_SUPPORTED;
    return result;
  }
  // 先确定所选 Pipeline 内的唯一结构候选；完整性通过不能挽救零候选或消除歧义。
  const MatchOutcome match =
      FindPipelineMatch(pipeline, messages, input PAE_OPERATION_COUNTS_ARGUMENT);
  if (match.match_count == 0U) {
    result.status = CodecStatus::UNKNOWN_MESSAGE;
    return result;
  }
  if (match.match_count != 1U) {
    result.status = CodecStatus::AMBIGUOUS_MESSAGE;
    return result;
  }

  result.message_index = match.message_index;
  const MessageExecutionPlan& message = messages[match.message_index];
  if (message.text_decode.has_value()) {
    // 文本分支先检查容量/别名/字符，再物化借用切片；不走 Binary 整数字段流程。
    result.required_field_count = message.text_decode_field_count;
    if (message.text_decode_field_count > field_slot_capacity) {
      result.status = CodecStatus::OUTPUT_SLOTS_TOO_SMALL;
      return result;
    }
    AddressRange input_range;
    AddressRange slot_range;
    if (!GetAddressRange(input.data, input.size, input_range) ||
        !GetArrayAddressRange(field_slots, message.text_decode_field_count,
                              sizeof(DecodedFieldSlot), slot_range)) {
      result.status = CodecStatus::INVALID_ARGUMENT;
      return result;
    }
    if (RangesOverlap(input_range, slot_range)) {
      result.status = CodecStatus::INPUT_OUTPUT_OVERLAP;
      return result;
    }
    const TextWalkStatus validation =
        WalkTextAction(*message.text_decode, message, input, true,
                       [](std::size_t, std::size_t, std::size_t) { return true; });
    if (validation != TextWalkStatus::MATCH) {
      result.status =
          validation == TextWalkStatus::INVALID_CHARACTER
              ? CodecStatus::ASCII_CHARACTER_NOT_ALLOWED
              : (validation == TextWalkStatus::INVALID_PLAN ? CodecStatus::INVALID_PLAN
                                                            : CodecStatus::UNKNOWN_MESSAGE);
      return result;
    }
    std::size_t output_index = 0U;
    const TextWalkStatus materialized =
        WalkTextAction(*message.text_decode, message, input, false,
                       [&](std::size_t field_index, std::size_t offset, std::size_t length) {
                         if (output_index >= message.text_decode_field_count) return false;
                         DecodedFieldSlot slot;
                         slot.field = FieldRef{&plan, match.message_index, field_index};
                         slot.value_kind = LogicalValueKind::BYTES;
                         slot.bytes_value = ByteView{input.data + offset, length};
                         field_slots[output_index++] = slot;
                         return true;
                       });
    if (materialized != TextWalkStatus::MATCH || output_index != message.text_decode_field_count) {
      result.status = CodecStatus::INVALID_PLAN;
      return result;
    }
    result.status = CodecStatus::OK;
    result.field_count = output_index;
    result.failed_field_index = kInvalidIndex;
    return result;
  }
  result.required_field_count = message.fields.size();
  // Binary 唯一候选后先检查完整输出容量和内存别名，再做长度/完整性/字段语义。
  if (message.fields.size() > field_slot_capacity) {
    result.status = CodecStatus::OUTPUT_SLOTS_TOO_SMALL;
    return result;
  }

  AddressRange input_range;
  AddressRange slot_range;
  if (!GetAddressRange(input.data, input.size, input_range) ||
      !GetArrayAddressRange(field_slots, message.fields.size(), sizeof(DecodedFieldSlot),
                            slot_range)) {
    result.status = CodecStatus::INVALID_ARGUMENT;
    return result;
  }
  if (RangesOverlap(input_range, slot_range)) {
    result.status = CodecStatus::INPUT_OUTPUT_OVERLAP;
    return result;
  }

  // 2. 核对长度和校验值，确认帧有效后再解析字段。
  if (!ComputedLengthDescriptorValid(message)) {
    result.status = CodecStatus::INVALID_PLAN;
    return result;
  }
  std::uint64_t actual_length = 0U;
  if (!ComputedLengthMatches(message, input.data, input.size,
                             actual_length PAE_OPERATION_COUNTS_ARGUMENT)) {
    result.status = CodecStatus::LENGTH_MISMATCH;
    if (message.computed_length.has_value()) {
      result.failed_field_index = message.computed_length->field_index;
    }
    return result;
  }

  if (!IntegrityDescriptorValid(message)) {
    result.status = CodecStatus::INVALID_PLAN;
    return result;
  }
  if (!IntegrityMatches(message, input.data, input.size PAE_OPERATION_COUNTS_ARGUMENT)) {
    result.status = CodecStatus::INTEGRITY_FAILED;
    return result;
  }

  std::size_t converted_field_count = 0U;

  if (message.bit_containers.size() > workspace.bit_container_values_.size()) {
    result.status = CodecStatus::INVALID_PLAN;
    return result;
  }
  for (std::size_t index = 0U; index < message.bit_containers.size(); ++index) {
    const auto& container = message.bit_containers[index];
    if (!LoadUnsigned(input.data + container.offset, container.width, container.byte_order,
                      workspace.bit_container_values_[index])) {
      result.status = CodecStatus::INVALID_PLAN;
      return result;
    }
  }

  bool tainted = false;
  // 预检转换和未知枚举策略，不发布字段；preserve 保留原值并标记 tainted。
  for (std::size_t field_index = 0U; field_index < message.fields.size(); ++field_index) {
    PAE_INCREMENT_OPERATION_COUNT(field_validation_visits);
    const FieldExecutionPlan& field = message.fields[field_index];
    if (plan.SchemaVersion() == "0.5"
        || plan.SchemaVersion() == "0.6"
        || plan.SchemaVersion() == "0.7"
        || plan.SchemaVersion() == "0.8"
        || plan.SchemaVersion() == "0.9"
    ) {
      if (!ConversionPlanValid(plan, field)) {
        result.status = CodecStatus::INVALID_PLAN;
        result.failed_field_index = field_index;
        return result;
      }
      if (HasConversion(field)) {
        if (field.conversion_slot >= workspace.decode_decimal_coefficients_.size() ||
            converted_field_count >= workspace.raw_integer_bits_.size()) {
          result.status = CodecStatus::INVALID_PLAN;
          result.failed_field_index = field_index;
          return result;
        }
        std::uint64_t raw_value = 0U;
        if (!LoadUnsigned(input.data + field.offset, field.width, field.byte_order, raw_value)) {
          result.status = CodecStatus::INVALID_PLAN;
          result.failed_field_index = field_index;
          return result;
        }
        Decimal64 logical;
        PAE_INCREMENT_OPERATION_COUNT(decimal_conversion_visits);
        const detail::DecimalArithmeticStatus status = ConvertDecode(
            plan.Conversions()[field.conversion_index], raw_value, field.width, logical);
        if (status != detail::DecimalArithmeticStatus::OK) {
          result.status = ToCodecStatus(status);
          result.conversion_error = ToConversionError(status);
          result.failed_field_index = field_index;
          return result;
        }
        workspace.decode_decimal_coefficients_[field.conversion_slot] = logical.coefficient;
        workspace.decode_decimal_scales_[field.conversion_slot] = logical.scale;
        workspace.raw_integer_bits_[converted_field_count] = raw_value;
        workspace.raw_integer_kinds_[converted_field_count] = field.value_type;
        workspace.raw_integer_field_indices_[converted_field_count] = field_index;
        ++converted_field_count;
        continue;
      }
    }
    if (field.value_type != ValueType::ENUM) {
      continue;
    }
    std::uint64_t raw_value = 0U;
    if (field.bit_container_index != kInvalidIndex) {
      raw_value =
          ExtractBitfield(workspace.bit_container_values_[field.bit_container_index], field);
    } else if (!LoadUnsigned(input.data + field.offset, field.width, field.byte_order, raw_value)) {
      result.status = CodecStatus::INVALID_PLAN;
      result.failed_field_index = field_index;
      return result;
    }
    if (FindEnumEntry(message, field, raw_value PAE_OPERATION_COUNTS_ARGUMENT) == kInvalidIndex) {
      if (field.unknown_enum_policy == UnknownEnumPolicy::REJECT) {
        result.status = CodecStatus::UNKNOWN_ENUM_VALUE;
        result.failed_field_index = field_index;
        return result;
      }
      tainted = true;
    }
  }

  // 语义预检成功后物化槽；raw 是 Wire 读取/提取值，转换后的 logical 单独保存。
  for (std::size_t field_index = 0U; field_index < message.fields.size(); ++field_index) {
    PAE_INCREMENT_OPERATION_COUNT(field_write_visits);
    const FieldExecutionPlan& field = message.fields[field_index];
    DecodedFieldSlot slot;
    slot.field = FieldRef{&plan, match.message_index, field_index};
    slot.value_kind = GetLogicalValueKind(field.value_type);
    if (HasConversion(field)) {
      slot.value_kind = LogicalValueKind::DECIMAL64;
      slot.decimal64_value =
          Decimal64{workspace.decode_decimal_coefficients_[field.conversion_slot],
                    workspace.decode_decimal_scales_[field.conversion_slot]};
      field_slots[field_index] = slot;
      continue;
    }
    if (field.value_type == ValueType::BYTES) {
      std::size_t byte_count = field.width;
      if (message.bounded_payload.has_value() &&
          field_index == message.bounded_payload->payload_field_index) {
        if (!ResolvePayloadLength(message, input.size, byte_count)) {
          result.status = CodecStatus::INVALID_PLAN;
          result.failed_field_index = field_index;
          return result;
        }
      }
      slot.bytes_value = ByteView{input.data + field.offset, byte_count};
    } else {
      std::uint64_t raw_value = 0U;
      if (field.bit_container_index != kInvalidIndex) {
        raw_value =
            ExtractBitfield(workspace.bit_container_values_[field.bit_container_index], field);
      } else if (!LoadUnsigned(input.data + field.offset, field.width, field.byte_order,
                               raw_value)) {
        result.status = CodecStatus::INVALID_PLAN;
        result.failed_field_index = field_index;
        return result;
      }
      if (field.value_type == ValueType::UINT64) {
        slot.uint64_value = raw_value;
      } else if (field.value_type == ValueType::INT64) {
        if (!InterpretSigned(raw_value, field.width, slot.int64_value)) {
          result.status = CodecStatus::INVALID_PLAN;
          result.failed_field_index = field_index;
          return result;
        }
      } else if (field.value_type == ValueType::BOOL) {
        slot.bool_value = raw_value != 0U;
      } else {
        const std::size_t entry_index =
            FindEnumEntry(message, field, raw_value PAE_OPERATION_COUNTS_ARGUMENT);
        slot.enum_value.raw_value = raw_value;
        slot.enum_value.known = entry_index != kInvalidIndex;
        if (slot.enum_value.known) {
          slot.enum_value.reference =
              EnumValueRef{&plan, match.message_index, field_index, entry_index};
        }
      }
    }
    field_slots[field_index] = slot;
  }

  result.status = CodecStatus::OK;
  result.field_count = message.fields.size();
  // 到此才发布有效数量及转换 raw 诊断；前面的失败返回保持 field_count 为 0。
  result.failed_field_index = kInvalidIndex;
  result.tainted = tainted;
  workspace.raw_integer_count_ = converted_field_count;
  workspace.raw_integer_message_index_ = match.message_index;
  return result;
}

EncodeResult EncodeCompleteRecord(const PlanBundle& plan, ExecutionWorkspace& workspace,
                                  std::size_t pipeline_index, std::size_t message_index,
                                  const EncodeFieldValue* values, std::size_t value_count,
                                  MutableByteBuffer output) noexcept {
  // 1. 先取得工作区，再检查管线、消息和输入字段。
  EncodeResult result;
  ExecutionWorkspaceLease lease(workspace);
  if (!lease.Acquired()) {
    result.status = CodecStatus::WORKSPACE_BUSY;
    return result;
  }
  workspace.raw_integer_count_ = 0U;
  workspace.raw_integer_message_index_ = kInvalidIndex;
#if defined(PAE_ENABLE_OPERATION_COUNTERS)
  workspace.operation_counts_ = CodecOperationCounts{};
  CodecOperationCounts& counts = workspace.operation_counts_;
#endif
  if (workspace.plan_scope_ != &plan) {
    result.status = CodecStatus::WORKSPACE_PLAN_MISMATCH;
    return result;
  }
  if (!internal::SupportsCompleteRecordSchema(plan.SchemaVersion())) {
    result.status = CodecStatus::INVALID_PLAN;
    return result;
  }
  if (values == nullptr && value_count != 0U) {
    return result;
  }

  AddressRange value_descriptor_range;
  if (!GetArrayAddressRange(values, value_count, sizeof(EncodeFieldValue),
                            value_descriptor_range) ||
      value_count > workspace.max_values_per_call_) {
    result.status = CodecStatus::INVALID_ARGUMENT;
    return result;
  }

  const auto& pipelines = plan.PipelineExecutionPlans();
  if (pipeline_index >= pipelines.size()) {
    return result;
  }
  const PipelineExecutionPlan& pipeline = pipelines[pipeline_index];
  const auto& messages = plan.MessageExecutionPlans();
  if (message_index >= messages.size() || !MessageIsAllowed(pipeline, message_index)) {
    result.status = CodecStatus::MESSAGE_NOT_ALLOWED;
    return result;
  }

  const MessageExecutionPlan& message = messages[message_index];
  result.required_size = message.frame_size;
  if ((plan.SchemaVersion() == "0.10"
       || plan.SchemaVersion() == "0.11"
       ) &&
      !message.text_encode.has_value()) {
    result.status = CodecStatus::OPERATION_NOT_SUPPORTED;
    result.required_size = 0U;
    return result;
  }
  // 输入准入先于输出写入；容量、别名以及消息具体的实际长度随后单独检查。
  const CodecStatus value_status =
      PrepareEncodeInputs(plan, message, message_index, values, value_count,
                          workspace.encode_value_indices_, workspace.encode_present_words_,
                          workspace.encode_conversion_raw_values_,
                          result PAE_OPERATION_COUNTS_ARGUMENT);
  if (value_status != CodecStatus::OK) {
    result.status = value_status;
    result.required_size = 0U;
    return result;
  }

  if (message.text_encode.has_value()) {
    std::size_t actual_size = 0U;
    for (std::size_t segment_index = 0U; segment_index < message.text_encode->segments.size();
         ++segment_index) {
      const auto& segment = message.text_encode->segments[segment_index];
      if (segment.kind == protocol_plan::TextSegmentKind::LITERAL) {
        if (segment.literal.size() > (std::numeric_limits<std::size_t>::max)() - actual_size) {
          result.status = CodecStatus::INVALID_PLAN;
          result.required_size = 0U;
          return result;
        }
        actual_size += segment.literal.size();
        continue;
      }
      if (segment.field_index >= message.fields.size()) {
        result.status = CodecStatus::INVALID_PLAN;
        result.required_size = 0U;
        return result;
      }
      const FieldExecutionPlan& field = message.fields[segment.field_index];
      if (!field.text_encode_input ||
          field.input_ordinal >= workspace.encode_value_indices_.size()) {
        result.status = CodecStatus::INVALID_PLAN;
        result.required_size = 0U;
        return result;
      }
      const ByteView bytes =
          values[workspace.encode_value_indices_[field.input_ordinal]].bytes_value;
      if (bytes.size > (std::numeric_limits<std::size_t>::max)() - actual_size) {
        result.status = CodecStatus::INVALID_PLAN;
        result.required_size = 0U;
        return result;
      }
      if (field.text_min_length != field.text_max_length &&
          segment_index + 1U < message.text_encode->segments.size()) {
        const auto& terminator = message.text_encode->segments[segment_index + 1U];
        if (terminator.kind != protocol_plan::TextSegmentKind::LITERAL ||
            FindFirstAcrossBoundary(bytes, terminator) != bytes.size) {
          result.status = CodecStatus::ASCII_TERMINATOR_CONFLICT;
          result.failed_field_index = segment.field_index;
          result.required_size = 0U;
          return result;
        }
      }
      actual_size += bytes.size;
    }
    result.required_size = actual_size;
    if (actual_size < message.text_encode->min_record_length ||
        actual_size > message.text_encode->max_record_length || actual_size > message.frame_size) {
      result.status = CodecStatus::FINAL_REVIEW_FAILED;
      result.required_size = 0U;
      return result;
    }
    if (output.data == nullptr) {
      result.status = CodecStatus::INVALID_ARGUMENT;
      return result;
    }
    if (output.capacity < actual_size) {
      result.status = CodecStatus::BUFFER_TOO_SMALL;
      return result;
    }
    AddressRange output_range;
    if (!GetAddressRange(output.data, actual_size, output_range)) {
      result.status = CodecStatus::INVALID_ARGUMENT;
      return result;
    }
    if (RangesOverlap(value_descriptor_range, output_range)) {
      result.status = CodecStatus::INPUT_OUTPUT_OVERLAP;
      return result;
    }
    for (std::size_t value_index = 0U; value_index < value_count; ++value_index) {
      AddressRange input_range;
      if (!GetAddressRange(values[value_index].bytes_value.data,
                           values[value_index].bytes_value.size, input_range)) {
        result.status = CodecStatus::INVALID_ARGUMENT;
        result.failed_value_index = value_index;
        return result;
      }
      if (RangesOverlap(input_range, output_range)) {
        result.status = CodecStatus::INPUT_OUTPUT_OVERLAP;
        result.failed_value_index = value_index;
        return result;
      }
    }
    std::size_t cursor = 0U;
    // 文本输出同样先写后复核；失败不回滚字节，仅拒绝交付有效长度。
    for (const auto& segment : message.text_encode->segments) {
      if (segment.kind == protocol_plan::TextSegmentKind::LITERAL) {
        for (const std::uint8_t byte : segment.literal) output.data[cursor++] = byte;
      } else {
        const FieldExecutionPlan& field = message.fields[segment.field_index];
        const ByteView bytes =
            values[workspace.encode_value_indices_[field.input_ordinal]].bytes_value;
        for (std::size_t index = 0U; index < bytes.size; ++index) {
          output.data[cursor++] = bytes.data[index];
        }
      }
    }
#if defined(PAE_ENABLE_OPERATION_COUNTERS)
    if (actual_size != 0U &&
        g_corrupt_ascii_before_final_review.exchange(false, std::memory_order_relaxed)) {
      output.data[actual_size - 1U] ^= 0x01U;
    }
#endif
    const ByteView encoded{output.data, actual_size};
    const TextWalkStatus reviewed = WalkTextAction(
        *message.text_encode, message, encoded, true,
        [&](std::size_t field_index, std::size_t offset, std::size_t length) {
          const FieldExecutionPlan& field = message.fields[field_index];
          if (!field.text_encode_input ||
              field.input_ordinal >= workspace.encode_value_indices_.size()) {
            return false;
          }
          const ByteView expected =
              values[workspace.encode_value_indices_[field.input_ordinal]].bytes_value;
          if (expected.size != length) return false;
          for (std::size_t index = 0U; index < length; ++index) {
            if (encoded.data[offset + index] != expected.data[index]) return false;
          }
          return true;
        });
    if (reviewed != TextWalkStatus::MATCH) {
      result.status = CodecStatus::FINAL_REVIEW_FAILED;
      return result;
    }
    result.status = CodecStatus::OK;
    result.bytes_written = actual_size;
    result.failed_value_index = kInvalidIndex;
    result.failed_field_index = kInvalidIndex;
    return result;
  }

  std::size_t actual_frame_size = message.frame_size;
  if (message.bounded_payload.has_value()) {
    const auto& bounded = *message.bounded_payload;
    if (bounded.payload_field_index >= message.fields.size()) {
      result.status = CodecStatus::FINAL_REVIEW_FAILED;
      result.required_size = 0U;
      return result;
    }
    const FieldExecutionPlan& payload_field = message.fields[bounded.payload_field_index];
    if (payload_field.input_ordinal >= workspace.encode_value_indices_.size()) {
      result.status = CodecStatus::FINAL_REVIEW_FAILED;
      result.required_size = 0U;
      return result;
    }
    const std::size_t payload_size =
        values[workspace.encode_value_indices_[payload_field.input_ordinal]].bytes_value.size;
    actual_frame_size = static_cast<std::size_t>(bounded.header_length) + payload_size +
                        static_cast<std::size_t>(bounded.trailer_length);
    if (actual_frame_size < bounded.min_frame_length ||
        actual_frame_size > bounded.max_frame_length) {
      result.status = CodecStatus::FINAL_REVIEW_FAILED;
      result.required_size = 0U;
      return result;
    }
    result.required_size = actual_frame_size;
  }

  if (output.data == nullptr) {
    result.status = CodecStatus::INVALID_ARGUMENT;
    return result;
  }
  if (output.capacity < actual_frame_size) {
    result.status = CodecStatus::BUFFER_TOO_SMALL;
    return result;
  }

  AddressRange output_range;
  if (!GetAddressRange(output.data, actual_frame_size, output_range)) {
    result.status = CodecStatus::INVALID_ARGUMENT;
    return result;
  }
  if (RangesOverlap(value_descriptor_range, output_range)) {
    result.status = CodecStatus::INPUT_OUTPUT_OVERLAP;
    return result;
  }
  for (std::size_t value_index = 0U; value_index < value_count; ++value_index) {
    PAE_INCREMENT_OPERATION_COUNT(alias_validation_visits);
    if (values[value_index].value_kind != LogicalValueKind::BYTES) {
      continue;
    }
    AddressRange input_range;
    if (!GetAddressRange(values[value_index].bytes_value.data, values[value_index].bytes_value.size,
                         input_range)) {
      result.status = CodecStatus::INVALID_ARGUMENT;
      result.failed_value_index = value_index;
      result.failed_field_index = values[value_index].field.field_index;
      return result;
    }
    if (RangesOverlap(input_range, output_range)) {
      result.status = CodecStatus::INPUT_OUTPUT_OVERLAP;
      result.failed_value_index = value_index;
      result.failed_field_index = values[value_index].field.field_index;
      return result;
    }
  }

  if (!ComputedLengthDescriptorValid(message)) {
    result.status = CodecStatus::FINAL_REVIEW_FAILED;
    return result;
  }

  // 从这里开始 Buffer 可被改写；任何后续失败都不能把已有字节当作有效报文。
  // 2. 写完字段后再回填长度和校验值。
  WriteFixedBytes(message, output.data PAE_OPERATION_COUNTS_ARGUMENT);
  if (!WriteFields(message, values, workspace.encode_value_indices_,
                   workspace.encode_conversion_raw_values_,
                   workspace.bit_container_values_, output.data PAE_OPERATION_COUNTS_ARGUMENT)) {
    result.status = CodecStatus::FINAL_REVIEW_FAILED;
    return result;
  }

  if (message.computed_length.has_value()) {
    const FrozenComputedLengthPlan& computed = *message.computed_length;
    std::size_t computed_value = static_cast<std::size_t>(computed.expected_value);
    if (message.bounded_payload.has_value()) {
      if (computed.scope == ComputedLengthScope::FRAME) computed_value = actual_frame_size;
      if (computed.scope == ComputedLengthScope::PAYLOAD) {
        computed_value = actual_frame_size -
                         static_cast<std::size_t>(message.bounded_payload->header_length) -
                         static_cast<std::size_t>(message.bounded_payload->trailer_length);
      }
    }
    PAE_INCREMENT_OPERATION_COUNT(computed_length_fields_generated);
    if (!StoreUnsigned(computed_value, output.data + computed.storage_offset,
                       computed.storage_width, computed.byte_order)) {
      result.status = CodecStatus::FINAL_REVIEW_FAILED;
      result.failed_field_index = computed.field_index;
      return result;
    }
  }

  if (!IntegrityDescriptorValid(message)) {
    result.status = CodecStatus::FINAL_REVIEW_FAILED;
    return result;
  }
  if (message.integrity.has_value()) {
    // 字段/容器及计算长度写完后生成校验，再从最终字节复算；不是来源认证。
    const auto& integrity = *message.integrity;
    ResolvedIntegrity resolved;
    if (!ResolveIntegrity(message, actual_frame_size, resolved)) {
      result.status = CodecStatus::FINAL_REVIEW_FAILED;
      return result;
    }
    if (integrity.algorithm == protocol_plan::IntegrityAlgorithm::SUM8) {
      output.data[resolved.storage_offset] =
          Sum8(output.data, resolved.range_offset, resolved.range_length,
               false PAE_OPERATION_COUNTS_ARGUMENT);
    }
    else {
      const std::uint32_t crc = Crc(integrity, output.data, resolved.range_offset,
                                    resolved.range_length, false PAE_OPERATION_COUNTS_ARGUMENT);
      if (!StoreUnsigned(crc, output.data + resolved.storage_offset, resolved.storage_width,
                         integrity.storage_byte_order)) {
        result.status = CodecStatus::FINAL_REVIEW_FAILED;
        return result;
      }
    }
#if defined(PAE_ENABLE_OPERATION_COUNTERS)
    if (g_corrupt_integrity_storage_before_final_review.exchange(false,
                                                                 std::memory_order_relaxed)) {
      output.data[resolved.storage_offset] ^= 0x01U;
    }
#endif
    if (!IntegrityMatches(message, output.data, actual_frame_size PAE_OPERATION_COUNTS_ARGUMENT)) {
      result.status = CodecStatus::FINAL_REVIEW_FAILED;
      return result;
    }
  }

#if defined(PAE_ENABLE_OPERATION_COUNTERS)
  if (message.computed_length.has_value() &&
      g_corrupt_computed_length_before_final_review.exchange(false, std::memory_order_relaxed)) {
    output.data[message.computed_length->storage_offset] ^= 0x01U;
  }
#endif
  std::uint64_t actual_length = 0U;
  if (!ComputedLengthMatches(message, output.data, actual_frame_size,
                             actual_length PAE_OPERATION_COUNTS_ARGUMENT)) {
    result.status = CodecStatus::FINAL_REVIEW_FAILED;
    if (message.computed_length.has_value()) {
      result.failed_field_index = message.computed_length->field_index;
    }
    return result;
  }

#if defined(PAE_ENABLE_OPERATION_COUNTERS)
  if (g_corrupt_decimal_field_before_final_review.exchange(false, std::memory_order_relaxed)) {
    for (const FieldExecutionPlan& field : message.fields) {
      if (HasConversion(field)) {
        output.data[field.offset] ^= 0x01U;
        break;
      }
    }
  }
#endif

  // 最终结构必须唯一且仍是目标消息，字段也须与输入/常量对应；不调用 Decode 绕过复核。
  const ByteView encoded{output.data, actual_frame_size};
  const MatchOutcome final_match =
      FindPipelineMatch(pipeline, messages, encoded PAE_OPERATION_COUNTS_ARGUMENT);
  if (final_match.match_count != 1U || final_match.message_index != message_index) {
    result.status = CodecStatus::FINAL_REVIEW_FAILED;
    return result;
  }
  // 3. 按接收端规则复查组包结果，再交回实际长度。
  const FieldVerificationStatus verification_status = VerifyFields(
      message, values, workspace.encode_value_indices_,
      plan, workspace.encode_conversion_raw_values_,
      output.data, actual_frame_size, result.failed_field_index PAE_OPERATION_COUNTS_ARGUMENT);
  if (verification_status == FieldVerificationStatus::INTERNAL_ERROR) {
    result.status = CodecStatus::INTERNAL_ERROR;
    return result;
  }
  if (verification_status == FieldVerificationStatus::MISMATCH) {
    result.status = CodecStatus::FINAL_REVIEW_FAILED;
    return result;
  }

  result.status = CodecStatus::OK;
  result.bytes_written = actual_frame_size;
  // 唯有此成功路径发布完整长度；required_size 单独表示容量需求，不等于交付。
  result.failed_value_index = kInvalidIndex;
  result.failed_field_index = kInvalidIndex;
  return result;
}

#if defined(PAE_ENABLE_OPERATION_COUNTERS)
namespace test_only {

void CorruptIntegrityStorageBeforeFinalReviewOnce() noexcept {
  g_corrupt_integrity_storage_before_final_review.store(true, std::memory_order_relaxed);
}

void CorruptAsciiOutputBeforeFinalReviewOnce() noexcept {
  g_corrupt_ascii_before_final_review.store(true, std::memory_order_relaxed);
}

void CorruptComputedLengthBeforeFinalReviewOnce() noexcept {
  g_corrupt_computed_length_before_final_review.store(true, std::memory_order_relaxed);
}

void CorruptDecimalFieldBeforeFinalReviewOnce() noexcept {
  g_corrupt_decimal_field_before_final_review.store(true, std::memory_order_relaxed);
}

void FailNextDecimalConversionOnce() noexcept {
  g_fail_next_decimal_conversion.store(true, std::memory_order_relaxed);
}

void FailNextDecimalFinalReviewOnce() noexcept {
  g_fail_next_decimal_final_review.store(true, std::memory_order_relaxed);
}

}  // namespace test_only
#endif

#undef PAE_INCREMENT_OPERATION_COUNT
#undef PAE_OPERATION_COUNTS_ARGUMENT
#undef PAE_OPERATION_COUNTS_PARAMETER

}  // namespace pae::protocol_core
