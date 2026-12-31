#include "pae/compiler.h"

#include "compiled_state_internal.h"

namespace pae {
namespace {

namespace internal = config_compiler;
namespace plan = protocol_plan;

// 【查询 01】ID 和名称借用冻结描述，查询不访问报文、不改变执行状态。
// 返回冻结字符串池的借用视图，不分配新文本；owner 移动/替换后按公开契约重新查询。
std::string_view Resolve(const internal::ProtocolMetadataStorage& metadata,
                         internal::DescriptionStringSpan span) noexcept {
  return metadata.Resolve(span);
}

// logical 类型可以与原始 Wire 类型不同：有转换的字段对业务呈现 DECIMAL64。
std::optional<ValueKind> MapValueKind(const plan::FieldExecutionPlan& field) noexcept {
  if (field.conversion_index != static_cast<std::size_t>(-1)) {
    return ValueKind::DECIMAL64;
  }
  switch (field.value_type) {
    case plan::ValueType::UINT64:
      return ValueKind::UINT64;
    case plan::ValueType::INT64:
      return ValueKind::INT64;
    case plan::ValueType::BYTES:
      return ValueKind::BYTES;
    case plan::ValueType::ENUM:
      return ValueKind::ENUM;
    case plan::ValueType::BOOL:
      return ValueKind::BOOL;
  }
  return std::nullopt;
}

std::optional<EncodeValueSource> MapEncodeValueSource(
    const plan::MessageExecutionPlan& message, const plan::FieldExecutionPlan& field) noexcept {
  if (message.text_decode.has_value() || message.text_encode.has_value()) {
    return message.text_encode.has_value() && field.text_encode_input
               ? EncodeValueSource::CALLER_INPUT
               : EncodeValueSource::NOT_REFERENCED;
  }
  switch (field.encode_source) {
    case plan::EncodeSource::INPUT:
      return EncodeValueSource::CALLER_INPUT;
    case plan::EncodeSource::CONSTANT:
      return EncodeValueSource::CONSTANT;
    case plan::EncodeSource::COMPUTED:
      return EncodeValueSource::COMPUTED;
  }
  return std::nullopt;
}

bool ContainsMessage(const plan::FrozenArray<std::size_t>& indices,
                     std::size_t message_index) noexcept {
  for (const std::size_t candidate : indices) {
    if (candidate == message_index) return true;
  }
  return false;
}

// 读取冻结候选集合与允许集合，不对实际 Frame 做候选选择；方向能力不等于执行成功。
bool IsDecodeCandidate(const plan::PipelineExecutionPlan& pipeline,
                       std::size_t message_index) noexcept {
  for (const auto& group : pipeline.candidate_groups) {
    if (ContainsMessage(group.message_indices, message_index)) return true;
  }
  if (ContainsMessage(pipeline.variable_message_indices, message_index)) return true;
  if (ContainsMessage(pipeline.text_message_indices, message_index)) return true;
  return false;
}

bool IsAllowedMessage(const plan::PipelineExecutionPlan& pipeline,
                      std::size_t message_index) noexcept {
  constexpr std::size_t kBitsPerWord = sizeof(std::uint64_t) * 8U;
  const std::size_t word_index = message_index / kBitsPerWord;
  if (word_index >= pipeline.allowed_message_words.size()) return false;
  const auto mask = std::uint64_t{1U} << (message_index % kBitsPerWord);
  return (pipeline.allowed_message_words[word_index] & mask) != 0U;
}

}  // namespace

// 描述里的 id/version 来自 Plan，展示文本来自 metadata；复制结构不复制其字符串内容。
std::optional<ProtocolDescription> CompiledProtocol::Protocol() const noexcept {
  if (!HasValue()) {
    return std::nullopt;
  }
  const auto& artifacts = impl_->state->Artifacts();
  const auto& plan_value = *artifacts.Plan();
  const auto& metadata = artifacts.Description();
  const auto& item = metadata.Protocol();
  return ProtocolDescription{
      plan_value.SchemaVersion(),          plan_value.ProtocolId(),
      plan_value.ProtocolVersion(),        Resolve(metadata, item.display_name),
      Resolve(metadata, item.description), Resolve(metadata, item.source_ref)};
}

std::size_t CompiledProtocol::PipelineCount() const noexcept {
  return HasValue() ? impl_->state->Artifacts().Plan()->Pipelines().size() : 0U;
}

std::optional<PipelineDescription> CompiledProtocol::Pipeline(std::size_t index) const noexcept {
  if (!HasValue()) {
    return std::nullopt;
  }
  const auto& artifacts = impl_->state->Artifacts();
  const auto& plan_value = *artifacts.Plan();
  const auto& metadata = artifacts.Description();
  if (index >= plan_value.Pipelines().size() || index >= metadata.Pipelines().size()) {
    return std::nullopt;
  }
  const auto& source = plan_value.Pipelines()[index];
  const auto& item = metadata.Pipelines()[index];
  return PipelineDescription{index,
                             source.id.View(),
                             source.direction_id.View(),
                             Resolve(metadata, item.display_name),
                             Resolve(metadata, item.description),
                             Resolve(metadata, item.source_ref),
                             source.message_indices.size()};
}

// 关联序号仅是该 Pipeline 的表内位置，需映射到全局 Message 索引后再用于查询/执行。
std::optional<std::size_t> CompiledProtocol::PipelineMessageIndex(
    std::size_t pipeline_index, std::size_t association_index) const noexcept {
  if (!HasValue()) {
    return std::nullopt;
  }
  const auto& pipelines = impl_->state->Artifacts().Plan()->Pipelines();
  if (pipeline_index >= pipelines.size() ||
      association_index >= pipelines[pipeline_index].message_indices.size()) {
    return std::nullopt;
  }
  const std::size_t message_index = pipelines[pipeline_index].message_indices[association_index];
  if (message_index >= MessageCount()) {
    return std::nullopt;
  }
  return message_index;
}

// 【查询 02】同一消息在不同 Pipeline 中的收发权限可能不同。
// 同时核对关联及允许集合，返回方向能力和字节容量；UPPER_BOUND 不是本次 Encode 长度。
std::optional<MessageExecutionDescription> CompiledProtocol::PipelineMessageExecution(
    std::size_t pipeline_index, std::size_t message_index) const noexcept {
  if (!HasValue()) return std::nullopt;
  const auto& plan_value = *impl_->state->Artifacts().Plan();
  const auto& pipelines = plan_value.Pipelines();
  const auto& pipeline_execution = plan_value.PipelineExecutionPlans();
  const auto& messages = plan_value.MessageExecutionPlans();
  if (pipeline_index >= pipelines.size() || pipeline_index >= pipeline_execution.size() ||
      message_index >= messages.size() ||
      !ContainsMessage(pipelines[pipeline_index].message_indices, message_index) ||
      !IsAllowedMessage(pipeline_execution[pipeline_index], message_index)) {
    return std::nullopt;
  }

  const auto& message = messages[message_index];
  MessageExecutionDescription output;
  output.pipeline_index = pipeline_index;
  output.message_index = message_index;
  output.decode_available = IsDecodeCandidate(pipeline_execution[pipeline_index], message_index);
  output.encode_available = true;
  if (message.text_decode.has_value() || message.text_encode.has_value()) {
    output.encode_available = message.text_encode.has_value();
    if (output.encode_available) {
      output.encode_output_size = message.text_encode->max_record_length;
      output.encode_output_size_kind =
          message.text_encode->min_record_length == message.text_encode->max_record_length
              ? EncodeOutputSizeKind::EXACT
              : EncodeOutputSizeKind::UPPER_BOUND;
    }
    return output;
  }
  if (output.encode_available) {
    if (message.bounded_payload.has_value()) {
      output.encode_output_size =
          static_cast<std::size_t>(message.bounded_payload->max_frame_length);
      output.encode_output_size_kind =
          message.bounded_payload->min_frame_length == message.bounded_payload->max_frame_length
              ? EncodeOutputSizeKind::EXACT
              : EncodeOutputSizeKind::UPPER_BOUND;
      return output;
    }
    output.encode_output_size = message.frame_size;
    output.encode_output_size_kind = EncodeOutputSizeKind::EXACT;
  }
  return output;
}

std::size_t CompiledProtocol::MessageCount() const noexcept {
  return HasValue() ? impl_->state->Artifacts().Plan()->Messages().size() : 0U;
}

std::optional<MessageDescription> CompiledProtocol::Message(std::size_t index) const noexcept {
  if (!HasValue()) {
    return std::nullopt;
  }
  const auto& artifacts = impl_->state->Artifacts();
  const auto& plan_value = *artifacts.Plan();
  const auto& metadata = artifacts.Description();
  if (index >= plan_value.Messages().size() || index >= metadata.Messages().size()) {
    return std::nullopt;
  }
  const auto& source = plan_value.Messages()[index];
  const auto& item = metadata.Messages()[index];
  if (item.field_begin > metadata.Fields().size() ||
      item.field_count > metadata.Fields().size() - item.field_begin ||
      item.field_count != source.fields.size()) {
    return std::nullopt;
  }
  return MessageDescription{index,
                            source.id.View(),
                            source.direction_id.View(),
                            Resolve(metadata, item.display_name),
                            Resolve(metadata, item.description),
                            Resolve(metadata, item.source_ref),
                            item.field_begin,
                            item.field_count};
}

std::size_t CompiledProtocol::FieldCount() const noexcept {
  return HasValue() ? impl_->state->Artifacts().Description().Fields().size() : 0U;
}

// 全局字段索引经 metadata 的消息区间换算成消息内索引，再与 Plan 字段核对。
std::optional<FieldDescription> CompiledProtocol::Field(std::size_t flat_index) const noexcept {
  if (!HasValue()) {
    return std::nullopt;
  }
  const auto& artifacts = impl_->state->Artifacts();
  const auto& plan_value = *artifacts.Plan();
  const auto& metadata = artifacts.Description();
  if (flat_index >= metadata.Fields().size()) {
    return std::nullopt;
  }
  for (std::size_t message_index = 0U; message_index < metadata.Messages().size();
       ++message_index) {
    const auto& message_metadata = metadata.Messages()[message_index];
    if (message_metadata.field_begin > flat_index ||
        flat_index - message_metadata.field_begin >= message_metadata.field_count) {
      continue;
    }
    const std::size_t field_index = flat_index - message_metadata.field_begin;
    if (message_index >= plan_value.Messages().size() ||
        field_index >= plan_value.Messages()[message_index].fields.size()) {
      return std::nullopt;
    }
    const auto& source = plan_value.Messages()[message_index].fields[field_index];
    const auto& execution_messages = plan_value.MessageExecutionPlans();
    const auto& item = metadata.Fields()[flat_index];
    if (message_index >= execution_messages.size() ||
        field_index >= execution_messages[message_index].fields.size() ||
        item.enum_begin > metadata.Enums().size() ||
        item.enum_count > metadata.Enums().size() - item.enum_begin ||
        item.enum_count != source.enum_entries.size()) {
      return std::nullopt;
    }
    const auto& execution_field = execution_messages[message_index].fields[field_index];
    const auto value_kind = MapValueKind(execution_field);
    const auto encode_source =
        MapEncodeValueSource(execution_messages[message_index], execution_field);
    if (!value_kind.has_value() || !encode_source.has_value()) return std::nullopt;
    return FieldDescription{flat_index,
                            message_index,
                            field_index,
                            source.id.View(),
                            Resolve(metadata, item.display_name),
                            Resolve(metadata, item.description),
                            Resolve(metadata, item.source_ref),
                            *value_kind,
                            *encode_source,
                            item.enum_begin,
                            item.enum_count};
  }
  return std::nullopt;
}

std::size_t CompiledProtocol::EnumCount() const noexcept {
  return HasValue() ? impl_->state->Artifacts().Description().Enums().size() : 0U;
}

std::optional<EnumDescription> CompiledProtocol::Enum(std::size_t flat_index) const noexcept {
  if (!HasValue()) {
    return std::nullopt;
  }
  const auto& artifacts = impl_->state->Artifacts();
  const auto& plan_value = *artifacts.Plan();
  const auto& metadata = artifacts.Description();
  if (flat_index >= metadata.Enums().size()) {
    return std::nullopt;
  }
  for (std::size_t field_flat_index = 0U; field_flat_index < metadata.Fields().size();
       ++field_flat_index) {
    const auto& field_metadata = metadata.Fields()[field_flat_index];
    if (field_metadata.enum_begin > flat_index ||
        flat_index - field_metadata.enum_begin >= field_metadata.enum_count) {
      continue;
    }
    const auto field = Field(field_flat_index);
    if (!field.has_value()) {
      return std::nullopt;
    }
    const std::size_t enum_index = flat_index - field_metadata.enum_begin;
    const auto& entries =
        plan_value.Messages()[field->message_index].fields[field->index_in_message].enum_entries;
    if (enum_index >= entries.size()) {
      return std::nullopt;
    }
    const auto& source = entries[enum_index];
    return EnumDescription{flat_index,
                           field_flat_index,
                           enum_index,
                           source.id.View(),
                           Resolve(metadata, metadata.Enums()[flat_index].display_name),
                           source.raw_value};
  }
  return std::nullopt;
}

// 计费快照来自 Plan/metadata，另加 facade；不是编译峰值、执行 Workspace 或进程 RSS。
CompileMemoryReport CompiledProtocol::MemoryReport() const noexcept {
  if (!HasValue()) {
    return {};
  }
  const auto& artifacts = impl_->state->Artifacts();
  const auto& plan_memory = artifacts.Plan()->GetPlanMemoryReport();
  const auto& metadata_memory = artifacts.DescriptionMemory();
  return CompileMemoryReport{plan_memory.accounted_total_bytes,
                             metadata_memory.accounted_total_bytes,
                             metadata_memory.allocation_count,
                             sizeof(Impl) + public_api_internal::CompiledState::FacadeBytes()};
}

}  // namespace pae
