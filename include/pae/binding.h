#pragma once

#include <array>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "pae/codec.h"
#include "pae/compiler.h"

namespace pae {

enum class BindingStatus {
  OK, INVALID_HANDLE, NOT_FOUND, WRONG_INSTANCE, WRONG_DIRECTION,
  WRONG_MESSAGE, TYPE_MISMATCH, STALE_VIEW, CODEC_ERROR, ALLOCATION_FAILED, SCRATCH_TOO_SMALL
};

template <typename T>
struct BindingResult {
  BindingStatus status = BindingStatus::INVALID_HANDLE;
  T value{};
  explicit operator bool() const noexcept { return status == BindingStatus::OK; }
};

enum class BindingLevel { PIPELINE, MESSAGE, FIELD, ENUM_ENTRY };

// 句柄保留冻结实例，默认构造和移出后的句柄不可用。
template <BindingLevel Level>
class BindingId final {
 private:
  std::shared_ptr<const void> owner_;
  std::string_view id_;
  std::string_view pipeline_id_;
  bool decode_ = false;
  bool encode_ = false;
  std::size_t pipeline_ = 0;
  FieldSelector field_;
  std::size_t flat_ = 0;
  std::size_t entry_ = 0;
  ValueKind kind_ = ValueKind::UINT64;
  friend class Binding;
  friend class BoundValue;
};

using PipelineId = BindingId<BindingLevel::PIPELINE>;
using MessageId = BindingId<BindingLevel::MESSAGE>;
using FieldId = BindingId<BindingLevel::FIELD>;
using EnumId = BindingId<BindingLevel::ENUM_ENTRY>;

using FieldBytes = std::vector<std::uint8_t>;
struct SnapshotEnum {
  std::uint64_t raw;
  std::optional<std::string> id;
};
struct SnapshotField {
  std::string id;
  std::variant<std::uint64_t, std::int64_t, bool, FieldBytes, SnapshotEnum, Decimal64> value;
};
struct DecodedSnapshot {
  std::string pipeline_id;
  std::string message_id;
  std::vector<SnapshotField> fields;
};

// Bytes 借用输入至 Encode 返回。类型和归属错误在 Encode 前统一报告。
class BoundValue final {
 public:
  PAE_API BoundValue(FieldId field, std::uint64_t value) noexcept;
  PAE_API BoundValue(FieldId field, std::int64_t value) noexcept;
  PAE_API BoundValue(FieldId field, bool value) noexcept;
  PAE_API BoundValue(FieldId field, ByteView value) noexcept;
  PAE_API BoundValue(FieldId field, Decimal64 value) noexcept;
  PAE_API explicit BoundValue(EnumId entry) noexcept;

 private:
  FieldId field_;
  EncodeValue value_;
  ValueKind kind_;
  friend class Binding;
};

// 查询期间 compiled 必须存活。运行时只需句柄和同一实例创建的 codec。
// Decode 返回底层借用视图，须在 codec 存活且视图有效期间读取或复制。
class PAE_API Binding final {
 public:
  [[nodiscard]] static BindingResult<PipelineId> Pipeline(const CompiledProtocol& compiled,
                                                        std::string_view id) noexcept;
  // Host 和 Framer 使用下标。先核对实例，再从同一计划取出描述，避免依赖声明顺序。
  [[nodiscard]] static BindingResult<PipelineDescription> Describe(
      const CompiledProtocol& compiled, const PipelineId& pipeline) noexcept;
  [[nodiscard]] static BindingResult<MessageId> Message(const CompiledProtocol& compiled,
                                                       const PipelineId& pipeline,
                                                       std::string_view id) noexcept;
  [[nodiscard]] static BindingResult<FieldId> Field(const CompiledProtocol& compiled,
                                                   const MessageId& message, std::string_view id,
                                                   std::optional<ValueKind> expected = std::nullopt) noexcept;
  [[nodiscard]] static BindingResult<EnumId> Enum(const CompiledProtocol& compiled,
                                                 const FieldId& field, std::string_view id) noexcept;
  [[nodiscard]] static BindingResult<DecodeResult> Decode(CompleteRecordCodec& codec,
                                                         const MessageId& message, ByteView frame) noexcept;
  [[nodiscard]] static BindingResult<DecodedFieldView> Read(const DecodedRecordView& record,
                                                           const FieldId& field) noexcept;
  // 快照拥有所选字段，分配失败时不返回部分结果。
  [[nodiscard]] static BindingResult<DecodedSnapshot> Snapshot(const DecodedRecordView& record,
                                                             const MessageId& message,
                                                             std::span<const FieldId> fields) noexcept;
  // 传入数组时使用栈上暂存区，动态长度可显式传入 scratch。
  [[nodiscard]] static BindingResult<EncodeResult> Encode(CompleteRecordCodec& codec,
                                                         const MessageId& message,
                                                         std::span<const BoundValue> values,
                                                         MutableByteBuffer output,
                                                         std::span<EncodeValue> scratch) noexcept;
  template <std::size_t N>
  static BindingResult<EncodeResult> Encode(CompleteRecordCodec& codec, const MessageId& message,
                                            const std::array<BoundValue, N>& values,
                                            MutableByteBuffer output) noexcept {
    return EncodeArray(codec, message, values, output, std::make_index_sequence<N>{});
  }

 private:
  template <std::size_t N, std::size_t... I>
  static BindingResult<EncodeResult> EncodeArray(CompleteRecordCodec& codec, const MessageId& message,
                                                const std::array<BoundValue, N>& values,
                                                MutableByteBuffer output, std::index_sequence<I...>) noexcept {
    std::array<EncodeValue, N> scratch{values[I].value_...};
    return Encode(codec, message, values, output, scratch);
  }
};

}  // namespace pae
