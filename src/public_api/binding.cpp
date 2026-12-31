#include "pae/binding.h"

#include "compiled_state_internal.h"

namespace pae {
namespace {

using Status = BindingStatus;

Status Check(const void* actual, const void* expected) noexcept {
  if (!actual || !expected) return Status::INVALID_HANDLE;
  return actual == expected ? Status::OK : Status::WRONG_INSTANCE;
}

Status CheckProtocol(const CompiledProtocol& compiled, const void* owner) noexcept {
  return Check(detail::CompiledProtocolAccess::Acquire(compiled).get(), owner);
}

}  // namespace

BindingResult<PipelineId> Binding::Pipeline(const CompiledProtocol& compiled,
                                            std::string_view id) noexcept {
  // 1. 保留冻结状态的引用，旧配置释放后也不会因地址复用而误认。
  auto state = detail::CompiledProtocolAccess::Acquire(compiled);
  if (!state) return {Status::INVALID_HANDLE};
  for (std::size_t i = 0; i < compiled.PipelineCount(); ++i) {
    const auto pipeline = compiled.Pipeline(i);
    if (!pipeline || pipeline->id != id) continue;
    try {
      PipelineId result;
      result.owner_ = std::shared_ptr<const void>(std::make_shared<decltype(state)>(state), state.get());
      result.pipeline_ = i;
      result.pipeline_id_ = pipeline->id;
      return {Status::OK, result};
    } catch (...) {
      return {Status::ALLOCATION_FAILED};
    }
  }
  return {Status::NOT_FOUND};
}

BindingResult<PipelineDescription> Binding::Describe(const CompiledProtocol& compiled,
                                                      const PipelineId& pipeline) noexcept {
  const auto status = CheckProtocol(compiled, pipeline.owner_.get());
  if (status != Status::OK) return {status};
  const auto description = compiled.Pipeline(pipeline.pipeline_);
  if (!description) return {Status::INVALID_HANDLE};
  return {Status::OK, *description};
}

BindingResult<MessageId> Binding::Message(const CompiledProtocol& compiled,
                                          const PipelineId& pipeline, std::string_view id) noexcept {
  const auto status = CheckProtocol(compiled, pipeline.owner_.get());
  if (status != Status::OK) return {status};
  // 2. 以执行计划中的实际许可为准，不能只比较方向名称。
  for (std::size_t i = 0; i < compiled.MessageCount(); ++i) {
    const auto message = compiled.Message(i);
    if (!message || message->id != id) continue;
    const auto execution = compiled.PipelineMessageExecution(pipeline.pipeline_, i);
    if (!execution || (!execution->decode_available && !execution->encode_available)) {
      return {Status::WRONG_DIRECTION};
    }
    MessageId result;
    result.owner_ = pipeline.owner_;
    result.pipeline_ = pipeline.pipeline_;
    result.pipeline_id_ = pipeline.pipeline_id_;
    result.id_ = message->id;
    result.field_.message_index = i;
    result.decode_ = execution->decode_available;
    result.encode_ = execution->encode_available;
    return {Status::OK, result};
  }
  return {Status::NOT_FOUND};
}

BindingResult<FieldId> Binding::Field(const CompiledProtocol& compiled, const MessageId& message,
                                      std::string_view id, std::optional<ValueKind> expected) noexcept {
  const auto status = CheckProtocol(compiled, message.owner_.get());
  if (status != Status::OK) return {status};
  const auto description = compiled.Message(message.field_.message_index);
  if (!description) return {Status::INVALID_HANDLE};
  for (std::size_t i = 0; i < description->field_count; ++i) {
    const auto field = compiled.Field(description->field_begin + i);
    if (!field || field->id != id) continue;
    if (expected && *expected != field->value_kind) return {Status::TYPE_MISMATCH};
    FieldId result;
    result.owner_ = message.owner_;
    result.pipeline_ = message.pipeline_;
    result.field_ = FieldSelector{description->index, i};
    result.flat_ = field->flat_index;
    result.id_ = field->id;
    result.kind_ = field->value_kind;
    return {Status::OK, result};
  }
  return {Status::NOT_FOUND};
}

BindingResult<EnumId> Binding::Enum(const CompiledProtocol& compiled, const FieldId& field,
                                    std::string_view id) noexcept {
  const auto status = CheckProtocol(compiled, field.owner_.get());
  if (status != Status::OK) return {status};
  if (field.kind_ != ValueKind::ENUM) return {Status::TYPE_MISMATCH};
  const auto description = compiled.Field(field.flat_);
  if (!description) return {Status::INVALID_HANDLE};
  for (std::size_t i = 0; i < description->enum_count; ++i) {
    const auto entry = compiled.Enum(description->enum_begin + i);
    if (!entry || entry->id != id) continue;
    EnumId result;
    result.owner_ = field.owner_;
    result.pipeline_ = field.pipeline_;
    result.field_ = field.field_;
    result.entry_ = i;
    result.kind_ = ValueKind::ENUM;
    return {Status::OK, result};
  }
  return {Status::NOT_FOUND};
}

BindingResult<DecodeResult> Binding::Decode(CompleteRecordCodec& codec, const MessageId& message,
                                            ByteView frame) noexcept {
  const auto status = Check(codec.FrozenIdentity(), message.owner_.get());
  if (status != Status::OK) return {status};
  if (!message.decode_) return {Status::WRONG_DIRECTION};
  auto decoded = codec.Decode(message.pipeline_, frame);
  if (decoded.status != CodecStatus::OK) return {Status::CODEC_ERROR, decoded};
  if (decoded.record.MessageIndex() != message.field_.message_index) {
    decoded.record = DecodedRecordView{};
    return {Status::WRONG_MESSAGE, decoded};
  }
  return {Status::OK, decoded};
}

BindingResult<DecodedFieldView> Binding::Read(const DecodedRecordView& record,
                                              const FieldId& field) noexcept {
  // 3. 先检查借用代次，再按字段选择器取值，兼容字段返回顺序不同的计划。
  if (!record.HasValue()) return {Status::STALE_VIEW};
  const auto status = Check(record.owner_->FrozenIdentity(), field.owner_.get());
  if (status != Status::OK) return {status};
  if (record.MessageIndex() != field.field_.message_index) return {Status::WRONG_MESSAGE};
  if (record.owner_->PublishedPipeline() != field.pipeline_) return {Status::WRONG_DIRECTION};
  auto view = record.Field(field.field_.field_index);
  if (!view || view->Field().field_index != field.field_.field_index) {
    for (std::size_t i = 0; i < record.FieldCount(); ++i) {
      view = record.Field(i);
      if (view && view->Field().field_index == field.field_.field_index) break;
    }
  }
  if (!view || view->Field().field_index != field.field_.field_index) return {Status::NOT_FOUND};
  if (view->Kind() != field.kind_) return {Status::TYPE_MISMATCH};
  return {Status::OK, *view};
}

BindingResult<DecodedSnapshot> Binding::Snapshot(const DecodedRecordView& record,
                                                const MessageId& message,
                                                std::span<const FieldId> fields) noexcept {
  if (!record.HasValue()) return {Status::STALE_VIEW};
  const auto status = Check(record.owner_->FrozenIdentity(), message.owner_.get());
  if (status != Status::OK) return {status};
  if (!message.decode_) return {Status::WRONG_DIRECTION};
  if (record.MessageIndex() != message.field_.message_index) return {Status::WRONG_MESSAGE};
  if (record.owner_->PublishedPipeline() != message.pipeline_) return {Status::WRONG_DIRECTION};
  try {
    // 4. 只复制选中的逻辑值，空字节串也不对空指针做运算。
    DecodedSnapshot snapshot;
    snapshot.pipeline_id = message.pipeline_id_;
    snapshot.message_id = message.id_;
    snapshot.fields.reserve(fields.size());
    for (const auto& field : fields) {
      const auto read = Read(record, field);
      if (!read) return {read.status};
      if (field.pipeline_ != message.pipeline_) return {Status::WRONG_DIRECTION};
      const auto& view = read.value;
      SnapshotField item;
      item.id = field.id_;
      switch (view.Kind()) {
        case ValueKind::UINT64: item.value = view.UInt64().value(); break;
        case ValueKind::INT64: item.value = view.Int64().value(); break;
        case ValueKind::BOOL: item.value = view.Bool().value(); break;
        case ValueKind::DECIMAL64: item.value = view.Decimal().value(); break;
        case ValueKind::BYTES: {
          const auto bytes = view.Bytes().value();
          FieldBytes copy;
          if (bytes.size) copy.assign(bytes.data, bytes.data + bytes.size);
          item.value = std::move(copy);
          break;
        }
        case ValueKind::ENUM: {
          SnapshotEnum entry{view.EnumRawValue().value(), std::nullopt};
          if (const auto index = view.KnownEnumFlatIndex()) {
            const auto* state = static_cast<const public_api_internal::CompiledState*>(field.owner_.get());
            const auto& artifacts = state->Artifacts();
            const auto& description = artifacts.Description().Fields()[field.flat_];
            const auto& entries = artifacts.Plan()->Messages()[field.field_.message_index]
                                      .fields[field.field_.field_index].enum_entries;
            const auto ordinal = *index - description.enum_begin;
            if (ordinal >= entries.size()) return {Status::TYPE_MISMATCH};
            entry.id = entries[ordinal].id.View();
          }
          item.value = std::move(entry);
          break;
        }
      }
      snapshot.fields.push_back(std::move(item));
    }
    return {Status::OK, std::move(snapshot)};
  } catch (const std::bad_optional_access&) {
    return {Status::TYPE_MISMATCH};
  } catch (...) {
    return {Status::ALLOCATION_FAILED};
  }
}

BoundValue::BoundValue(FieldId field, std::uint64_t value) noexcept
    : field_(field), value_(EncodeValue::UInt64(field.field_, value)), kind_(ValueKind::UINT64) {}
BoundValue::BoundValue(FieldId field, std::int64_t value) noexcept
    : field_(field), value_(EncodeValue::Int64(field.field_, value)), kind_(ValueKind::INT64) {}
BoundValue::BoundValue(FieldId field, bool value) noexcept
    : field_(field), value_(EncodeValue::Bool(field.field_, value)), kind_(ValueKind::BOOL) {}
BoundValue::BoundValue(FieldId field, ByteView value) noexcept
    : field_(field), value_(EncodeValue::Bytes(field.field_, value)), kind_(ValueKind::BYTES) {}
BoundValue::BoundValue(FieldId field, Decimal64 value) noexcept
    : field_(field), value_(EncodeValue::Decimal(field.field_, value)), kind_(ValueKind::DECIMAL64) {}
BoundValue::BoundValue(EnumId entry) noexcept
    : value_(EncodeValue::Enum(EnumSelector{entry.field_.message_index, entry.field_.field_index,
                                            entry.entry_})), kind_(ValueKind::ENUM) {
  field_.owner_ = entry.owner_;
  field_.pipeline_ = entry.pipeline_;
  field_.field_ = entry.field_;
  field_.kind_ = entry.kind_;
}

BindingResult<EncodeResult> Binding::Encode(CompleteRecordCodec& codec, const MessageId& message,
                                            std::span<const BoundValue> values, MutableByteBuffer output,
                                            std::span<EncodeValue> scratch) noexcept {
  const auto status = Check(codec.FrozenIdentity(), message.owner_.get());
  if (status != Status::OK) return {status};
  if (!message.encode_) return {Status::WRONG_DIRECTION};
  if (scratch.size() < values.size()) return {Status::SCRATCH_TOO_SMALL};
  // 5. 全部输入通过关联检查后，再交给原有 Codec 执行组包。
  for (std::size_t i = 0; i < values.size(); ++i) {
    const auto& input = values[i];
    const auto& field = input.field_;
    const auto identity = Check(field.owner_.get(), message.owner_.get());
    if (identity != Status::OK) return {identity};
    if (field.pipeline_ != message.pipeline_) return {Status::WRONG_DIRECTION};
    if (field.field_.message_index != message.field_.message_index) return {Status::WRONG_MESSAGE};
    if (field.kind_ != input.kind_) return {Status::TYPE_MISMATCH};
    scratch[i] = input.value_;
  }
  const auto encoded = codec.Encode(message.pipeline_, message.field_.message_index,
                                    scratch.data(), values.size(), output);
  return {encoded.status == CodecStatus::OK ? Status::OK : Status::CODEC_ERROR, encoded};
}

}  // namespace pae
