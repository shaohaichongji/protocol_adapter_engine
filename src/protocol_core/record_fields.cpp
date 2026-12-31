#include "record_fields_internal.h"

#include "record_bytes_internal.h"
#include "record_integrity_internal.h"

namespace pae::protocol_core::codec_internal {

#if defined(PAE_ENABLE_OPERATION_COUNTERS)
std::atomic<bool> g_fail_next_decimal_conversion{false};
std::atomic<bool> g_fail_next_decimal_final_review{false};
#endif

std::size_t FindEnumEntry(const MessageExecutionPlan& message, const FieldExecutionPlan& field,
                          std::uint64_t raw_value PAE_OPERATION_COUNTS_PARAMETER) noexcept {
  std::size_t first = field.enum_lookup_begin;
  std::size_t last = field.enum_lookup_begin + field.enum_lookup_count;
  while (first < last) {
    PAE_INCREMENT_OPERATION_COUNT(enum_search_steps);
    const std::size_t middle = first + (last - first) / 2U;
    const auto& entry = message.enum_lookup_entries[middle];
    if (entry.raw_value < raw_value) {
      first = middle + 1U;
    } else {
      last = middle;
    }
  }
  const std::size_t end = field.enum_lookup_begin + field.enum_lookup_count;
  if (first == end || message.enum_lookup_entries[first].raw_value != raw_value) {
    return kInvalidIndex;
  }
  return message.enum_lookup_entries[first].entry_index;
}

LogicalValueKind GetLogicalValueKind(ValueType value_type) noexcept {
  switch (value_type) {
    case ValueType::UINT64:
      return LogicalValueKind::UINT64;
    case ValueType::INT64:
      return LogicalValueKind::INT64;
    case ValueType::BYTES:
      return LogicalValueKind::BYTES;
    case ValueType::ENUM:
      return LogicalValueKind::ENUM;
    case ValueType::BOOL:
      return LogicalValueKind::BOOL;
  }
  return LogicalValueKind::UINT64;
}

bool HasConversion(const FieldExecutionPlan& field) noexcept {
  return field.conversion_index != kInvalidIndex;
}

ConversionError ToConversionError(detail::DecimalArithmeticStatus status) noexcept {
  switch (status) {
    case detail::DecimalArithmeticStatus::DECIMAL_SCALE_OUT_OF_RANGE:
      return ConversionError::DECIMAL_SCALE_OUT_OF_RANGE;
    case detail::DecimalArithmeticStatus::RAW_NOT_INTEGRAL:
      return ConversionError::RAW_NOT_INTEGRAL;
    case detail::DecimalArithmeticStatus::RAW_OUT_OF_RANGE:
      return ConversionError::RAW_OUT_OF_RANGE;
    case detail::DecimalArithmeticStatus::LOGICAL_OUT_OF_RANGE:
      return ConversionError::LOGICAL_OUT_OF_RANGE;
    case detail::DecimalArithmeticStatus::OK:
    case detail::DecimalArithmeticStatus::INTERNAL_ERROR:
      return ConversionError::NONE;
  }
  return ConversionError::NONE;
}

CodecStatus ToCodecStatus(detail::DecimalArithmeticStatus status) noexcept {
  switch (status) {
    case detail::DecimalArithmeticStatus::DECIMAL_SCALE_OUT_OF_RANGE:
      return CodecStatus::INVALID_ARGUMENT;
    case detail::DecimalArithmeticStatus::INTERNAL_ERROR:
      return CodecStatus::INTERNAL_ERROR;
    case detail::DecimalArithmeticStatus::RAW_NOT_INTEGRAL:
    case detail::DecimalArithmeticStatus::RAW_OUT_OF_RANGE:
    case detail::DecimalArithmeticStatus::LOGICAL_OUT_OF_RANGE:
      return CodecStatus::VALUE_NOT_REPRESENTABLE;
    case detail::DecimalArithmeticStatus::OK:
      return CodecStatus::OK;
  }
  return CodecStatus::INTERNAL_ERROR;
}

bool ConversionPlanValid(const PlanBundle& plan, const FieldExecutionPlan& field) noexcept {
  if (!HasConversion(field)) return true;
  return (plan.SchemaVersion() == "0.5"
          || plan.SchemaVersion() == "0.6"
          || plan.SchemaVersion() == "0.7"
          || plan.SchemaVersion() == "0.8"
          || plan.SchemaVersion() == "0.9"
          ) &&
         field.conversion_index < plan.Conversions().size() &&
         field.conversion_slot != kInvalidIndex && field.bit_container_index == kInvalidIndex &&
         field.encode_source == EncodeSource::INPUT &&
         plan.Conversions()[field.conversion_index].raw_value_type == field.value_type;
}
namespace {
detail::DecimalArithmeticStatus ConvertEncode(
    const protocol_plan::LinearConversionDescriptor& conversion, Decimal64 logical,
    std::size_t width, std::uint64_t& raw) noexcept {
#if defined(PAE_ENABLE_OPERATION_COUNTERS)
  if (g_fail_next_decimal_conversion.exchange(false, std::memory_order_relaxed)) {
    return detail::DecimalArithmeticStatus::INTERNAL_ERROR;
  }
#endif
  return detail::EncodeDecimal(conversion, logical, width, raw);
}
}  // namespace

detail::DecimalArithmeticStatus ConvertDecode(
    const protocol_plan::LinearConversionDescriptor& conversion, std::uint64_t raw,
    std::size_t width, Decimal64& logical) noexcept {
#if defined(PAE_ENABLE_OPERATION_COUNTERS)
  if (g_fail_next_decimal_conversion.exchange(false, std::memory_order_relaxed)) {
    return detail::DecimalArithmeticStatus::INTERNAL_ERROR;
  }
#endif
  return detail::DecodeDecimal(conversion, raw, width, logical);
}
namespace {
bool ValueKindMatches(LogicalValueKind value_kind, ValueType value_type) noexcept {
  return value_kind == GetLogicalValueKind(value_type);
}

bool IsPresent(const std::vector<std::uint64_t>& words, std::size_t ordinal) noexcept {
  const std::size_t word_index = ordinal / kPresenceWordBits;
  const auto mask = std::uint64_t{1U} << (ordinal % kPresenceWordBits);
  return (words[word_index] & mask) != 0U;
}

void MarkPresent(std::vector<std::uint64_t>& words, std::size_t ordinal) noexcept {
  const std::size_t word_index = ordinal / kPresenceWordBits;
  const auto mask = std::uint64_t{1U} << (ordinal % kPresenceWordBits);
  words[word_index] |= mask;
}
}  // namespace

// 1. 先核对输入并记录字段位置，检查通过后才写入输出。
// 建立 input_ordinal -> values 序号映射和存在位图，先拒绝引用/重复/覆盖/缺失等输入。
// 转换代际的值检查按字段顺序执行；此阶段尚不写输出，不按输入顺序决定 Wire 布局。
CodecStatus PrepareEncodeInputs(const PlanBundle& plan, const MessageExecutionPlan& message,
                                std::size_t message_index, const EncodeFieldValue* values,
                                std::size_t value_count, std::vector<std::size_t>& value_indices,
                                std::vector<std::uint64_t>& present_words,
                                std::vector<std::uint64_t>& conversion_raw_values,
                                EncodeResult& result PAE_OPERATION_COUNTS_PARAMETER) noexcept {
  if (message.required_input_count > value_indices.size() ||
      PresenceWordCount(message.required_input_count) > present_words.size()) {
    return CodecStatus::INVALID_PLAN;
  }
  const std::size_t presence_word_count = PresenceWordCount(message.required_input_count);
  for (std::size_t word_index = 0U; word_index < presence_word_count; ++word_index) {
    PAE_INCREMENT_OPERATION_COUNT(presence_word_clear_visits);
    present_words[word_index] = 0U;
  }

  for (std::size_t value_index = 0U; value_index < value_count; ++value_index) {
    PAE_INCREMENT_OPERATION_COUNT(input_values_visited);
    const EncodeFieldValue& value = values[value_index];
    result.failed_value_index = value_index;
    if (value.field.plan_scope != &plan || value.field.message_index != message_index ||
        value.field.field_index >= message.fields.size()) {
      return CodecStatus::FIELD_REFERENCE_MISMATCH;
    }

    result.failed_field_index = value.field.field_index;
    PAE_INCREMENT_OPERATION_COUNT(field_validation_visits);
    const FieldExecutionPlan& field = message.fields[value.field.field_index];
    if ((plan.SchemaVersion() == "0.10"
         || plan.SchemaVersion() == "0.11"
         ) &&
        !field.text_encode_input) {
      return CodecStatus::FIELD_REFERENCE_MISMATCH;
    }
    if (field.encode_source != EncodeSource::INPUT) {
      if (field.encode_source == EncodeSource::COMPUTED) {
        return CodecStatus::COMPUTED_FIELD_OVERRIDE;
      }
      return CodecStatus::CONSTANT_FIELD_OVERRIDE;
    }
    if (field.input_ordinal >= message.required_input_count) {
      return CodecStatus::INVALID_PLAN;
    }
    if (IsPresent(present_words, field.input_ordinal)) {
      return CodecStatus::DUPLICATE_FIELD;
    }
    const bool defer_value_validation = plan.SchemaVersion() == "0.5"
                                        || plan.SchemaVersion() == "0.6"
                                        || plan.SchemaVersion() == "0.7"
                                        || plan.SchemaVersion() == "0.8"
                                        || plan.SchemaVersion() == "0.9"
        ;
    if (!defer_value_validation && !ValueKindMatches(value.value_kind, field.value_type)) {
      return CodecStatus::TYPE_MISMATCH;
    }

    if (!defer_value_validation && field.value_type == ValueType::UINT64) {
      if (!(field.bit_container_index != kInvalidIndex
                ? FitsUnsignedBits(value.uint64_value, field.bit_width)
                : FitsUnsignedWidth(value.uint64_value, field.width))) {
        return CodecStatus::VALUE_NOT_REPRESENTABLE;
      }
    } else if (!defer_value_validation && field.value_type == ValueType::INT64) {
      if (!FitsSignedWidth(value.int64_value, field.width)) {
        return CodecStatus::VALUE_NOT_REPRESENTABLE;
      }
    } else if (!defer_value_validation && field.value_type == ValueType::BYTES) {
      if (plan.SchemaVersion() == "0.10"
          || plan.SchemaVersion() == "0.11"
      ) {
        if (value.bytes_value.size < field.text_min_length ||
            value.bytes_value.size > field.text_max_length) {
          return CodecStatus::BYTES_LENGTH_MISMATCH;
        }
        AddressRange unused;
        if (!GetAddressRange(value.bytes_value.data, value.bytes_value.size, unused)) {
          return CodecStatus::INVALID_ARGUMENT;
        }
        for (std::size_t index = 0U; index < value.bytes_value.size; ++index) {
          if (!IsAllowedAscii(field, value.bytes_value.data[index])) {
            return CodecStatus::ASCII_CHARACTER_NOT_ALLOWED;
          }
        }
      } else
      {
        const bool bounded_payload =
            message.bounded_payload.has_value() &&
            value.field.field_index == message.bounded_payload->payload_field_index;
        if (bounded_payload
                ? (value.bytes_value.size < message.bounded_payload->min_payload_length ||
                   value.bytes_value.size > message.bounded_payload->max_payload_length)
                : value.bytes_value.size != field.width) {
          return CodecStatus::BYTES_LENGTH_MISMATCH;
        }
        AddressRange unused;
        if (!GetAddressRange(value.bytes_value.data, value.bytes_value.size, unused)) {
          return CodecStatus::INVALID_ARGUMENT;
        }
      }
    } else if (!defer_value_validation && field.value_type == ValueType::BOOL) {
      // Native bool has no alternate numeric or string representation in the Core API.
    } else if (!defer_value_validation &&
               (value.enum_value.plan_scope != &plan ||
                value.enum_value.message_index != message_index ||
                value.enum_value.field_index != value.field.field_index ||
                value.enum_value.entry_index >= field.enum_values_count)) {
      return CodecStatus::ENUM_REFERENCE_MISMATCH;
    }

    value_indices[field.input_ordinal] = value_index;
    MarkPresent(present_words, field.input_ordinal);
  }

  result.failed_value_index = kInvalidIndex;
  for (std::size_t field_index = 0U; field_index < message.fields.size(); ++field_index) {
    PAE_INCREMENT_OPERATION_COUNT(required_field_scan_visits);
    const FieldExecutionPlan& field = message.fields[field_index];
    result.failed_field_index = field_index;
    if (field.encode_source == EncodeSource::INPUT &&
        (plan.SchemaVersion() != "0.10"
             && plan.SchemaVersion() != "0.11"
         || field.text_encode_input) &&
        !IsPresent(present_words, field.input_ordinal)) {
      return CodecStatus::MISSING_FIELD;
    }
  }
  if (plan.SchemaVersion() == "0.5"
      || plan.SchemaVersion() == "0.6"
      || plan.SchemaVersion() == "0.7"
      || plan.SchemaVersion() == "0.8"
      || plan.SchemaVersion() == "0.9"
  ) {
    for (std::size_t field_index = 0U; field_index < message.fields.size(); ++field_index) {
      const FieldExecutionPlan& field = message.fields[field_index];
      if (field.encode_source != EncodeSource::INPUT) continue;
      result.failed_field_index = field_index;
      const std::size_t value_index = value_indices[field.input_ordinal];
      result.failed_value_index = value_index;
      const EncodeFieldValue& value = values[value_index];
      if (!ConversionPlanValid(plan, field)) return CodecStatus::INVALID_PLAN;
      if (HasConversion(field)) {
        if (field.conversion_slot >= conversion_raw_values.size()) return CodecStatus::INVALID_PLAN;
        if (value.value_kind != LogicalValueKind::DECIMAL64) return CodecStatus::TYPE_MISMATCH;
        PAE_INCREMENT_OPERATION_COUNT(decimal_conversion_visits);
        const detail::DecimalArithmeticStatus status =
            ConvertEncode(plan.Conversions()[field.conversion_index], value.decimal64_value,
                          field.width, conversion_raw_values[field.conversion_slot]);
        if (status != detail::DecimalArithmeticStatus::OK) {
          result.conversion_error = ToConversionError(status);
          return ToCodecStatus(status);
        }
        continue;
      }
      if (!ValueKindMatches(value.value_kind, field.value_type)) return CodecStatus::TYPE_MISMATCH;
      if (field.value_type == ValueType::UINT64) {
        if (!(field.bit_container_index != kInvalidIndex
                  ? FitsUnsignedBits(value.uint64_value, field.bit_width)
                  : FitsUnsignedWidth(value.uint64_value, field.width))) {
          return CodecStatus::VALUE_NOT_REPRESENTABLE;
        }
      } else if (field.value_type == ValueType::INT64) {
        if (!FitsSignedWidth(value.int64_value, field.width)) {
          return CodecStatus::VALUE_NOT_REPRESENTABLE;
        }
      } else if (field.value_type == ValueType::BYTES) {
        const bool bounded_payload = message.bounded_payload.has_value() &&
                                     field_index == message.bounded_payload->payload_field_index;
        if (bounded_payload
                ? (value.bytes_value.size < message.bounded_payload->min_payload_length ||
                   value.bytes_value.size > message.bounded_payload->max_payload_length)
                : value.bytes_value.size != field.width) {
          return CodecStatus::BYTES_LENGTH_MISMATCH;
        }
        AddressRange unused;
        if (!GetAddressRange(value.bytes_value.data, value.bytes_value.size, unused)) {
          return CodecStatus::INVALID_ARGUMENT;
        }
      } else if (field.value_type == ValueType::ENUM &&
                 (value.enum_value.plan_scope != &plan ||
                  value.enum_value.message_index != message_index ||
                  value.enum_value.field_index != field_index ||
                  value.enum_value.entry_index >= field.enum_values_count)) {
        return CodecStatus::ENUM_REFERENCE_MISMATCH;
      }
    }
  }
  result.failed_field_index = kInvalidIndex;
  result.failed_value_index = kInvalidIndex;
  return CodecStatus::OK;
}
namespace {
std::uint64_t GetEncodeRawValue(const MessageExecutionPlan& message,
                                const FieldExecutionPlan& field, const EncodeFieldValue* values,
                                const std::vector<std::size_t>& value_indices
                                ,
                                const std::vector<std::uint64_t>& conversion_raw_values
                                ) noexcept {
  if (HasConversion(field)) return conversion_raw_values[field.conversion_slot];
  if (field.value_type == ValueType::INT64) {
    const std::int64_t signed_value = field.encode_source == EncodeSource::CONSTANT
                                          ? field.signed_constant_value
                                          : values[value_indices[field.input_ordinal]].int64_value;
    std::uint64_t raw = static_cast<std::uint64_t>(signed_value);
    if (field.width < 8U) {
      raw &= (std::uint64_t{1U} << static_cast<unsigned>(field.width * 8U)) - 1U;
    }
    return raw;
  }
  if (field.encode_source == EncodeSource::CONSTANT) {
    return field.constant_value;
  }
  const EncodeFieldValue& value = values[value_indices[field.input_ordinal]];
  if (field.value_type == ValueType::ENUM) {
    return message.enum_raw_values[field.enum_values_begin + value.enum_value.entry_index];
  }
  if (field.value_type == ValueType::BOOL) {
    return value.bool_value ? 1U : 0U;
  }
  return value.uint64_value;
}
}  // namespace

void WriteFixedBytes(const MessageExecutionPlan& message,
                     std::uint8_t* output PAE_OPERATION_COUNTS_PARAMETER) noexcept {
  for (const auto& fixed_byte : message.fixed_bytes) {
    PAE_INCREMENT_OPERATION_COUNT(fixed_byte_write_visits);
    output[fixed_byte.offset] = fixed_byte.value;
  }
}

bool WriteFields(const MessageExecutionPlan& message, const EncodeFieldValue* values,
                 const std::vector<std::size_t>& value_indices,
                 const std::vector<std::uint64_t>& conversion_raw_values,
                 std::vector<std::uint64_t>& container_values,
                 std::uint8_t* output PAE_OPERATION_COUNTS_PARAMETER) noexcept {
  if (message.bit_containers.size() > container_values.size()) {
    return false;
  }
  for (std::size_t index = 0U; index < message.bit_containers.size(); ++index) {
    // 从显式基础值开始，不读取输出旧内容；成员清位后写入，未覆盖位保留基础值。
    container_values[index] = message.bit_containers[index].base_value;
  }
  for (const FieldExecutionPlan& field : message.fields) {
    PAE_INCREMENT_OPERATION_COUNT(field_write_visits);
    if (field.encode_source == EncodeSource::COMPUTED) {
      continue;
    }
    if (field.value_type == ValueType::BYTES) {
      const ByteView bytes = values[value_indices[field.input_ordinal]].bytes_value;
      for (std::size_t index = 0U; index < bytes.size; ++index) {
        PAE_INCREMENT_OPERATION_COUNT(bytes_write_visits);
        output[field.offset + index] = bytes.data[index];
      }
      continue;
    }
    const std::uint64_t raw_value = GetEncodeRawValue(message, field, values, value_indices
                                                      ,
                                                      conversion_raw_values
    );
    if (field.bit_container_index != kInvalidIndex) {
      std::uint64_t& container = container_values[field.bit_container_index];
      container = (container & ~field.bit_mask) | ((raw_value << field.bit_shift) & field.bit_mask);
      continue;
    }
    if (!StoreUnsigned(raw_value, output + field.offset, field.width, field.byte_order)) {
      return false;
    }
  }
  for (std::size_t index = 0U; index < message.bit_containers.size(); ++index) {
    const auto& container = message.bit_containers[index];
    if (!StoreUnsigned(container_values[index], output + container.offset, container.width,
                       container.byte_order)) {
      return false;
    }
  }
  return true;
}
// 2. 从输出重新读取各字段，检查实际写入的值。
FieldVerificationStatus VerifyFields(
    const MessageExecutionPlan& message, const EncodeFieldValue* values,
    const std::vector<std::size_t>& value_indices,
    const PlanBundle& plan, const std::vector<std::uint64_t>& conversion_raw_values,
    const std::uint8_t* output, std::size_t frame_size,
    std::size_t& failed_field_index PAE_OPERATION_COUNTS_PARAMETER) noexcept {
  for (std::size_t field_index = 0U; field_index < message.fields.size(); ++field_index) {
    PAE_INCREMENT_OPERATION_COUNT(field_verify_visits);
    const FieldExecutionPlan& field = message.fields[field_index];
    if (field.encode_source == EncodeSource::COMPUTED) {
      std::uint64_t actual = 0U;
      if (!message.computed_length.has_value() ||
          message.computed_length->field_index != field_index ||
          !LoadUnsigned(output + field.offset, field.width, field.byte_order, actual) ||
          actual != ([&]() noexcept {
            if (message.bounded_payload.has_value()) {
              std::size_t payload_length = 0U;
              if (!ResolvePayloadLength(message, frame_size, payload_length)) return kInvalidIndex;
              if (message.computed_length->scope == ComputedLengthScope::FRAME) return frame_size;
              if (message.computed_length->scope == ComputedLengthScope::PAYLOAD) {
                return payload_length;
              }
            }
            return static_cast<std::size_t>(message.computed_length->expected_value);
          })()) {
        failed_field_index = field_index;
        return FieldVerificationStatus::MISMATCH;
      }
      continue;
    }
    if (field.value_type == ValueType::BYTES) {
      const ByteView bytes = values[value_indices[field.input_ordinal]].bytes_value;
      for (std::size_t index = 0U; index < bytes.size; ++index) {
        PAE_INCREMENT_OPERATION_COUNT(bytes_verify_visits);
        if (output[field.offset + index] != bytes.data[index]) {
          failed_field_index = field_index;
          return FieldVerificationStatus::MISMATCH;
        }
      }
      continue;
    }
    std::uint64_t actual = 0U;
    const std::uint64_t expected = GetEncodeRawValue(message, field, values, value_indices
                                                     ,
                                                     conversion_raw_values
    );
    if (field.bit_container_index != kInvalidIndex) {
      const auto& container = message.bit_containers[field.bit_container_index];
      std::uint64_t container_value = 0U;
      if (!LoadUnsigned(output + container.offset, container.width, container.byte_order,
                        container_value)) {
        failed_field_index = field_index;
        return FieldVerificationStatus::MISMATCH;
      }
      actual = ExtractBitfield(container_value, field);
    } else if (!LoadUnsigned(output + field.offset, field.width, field.byte_order, actual)) {
      failed_field_index = field_index;
      return FieldVerificationStatus::MISMATCH;
    }
    if (HasConversion(field)) {
      Decimal64 actual_logical;
      PAE_INCREMENT_OPERATION_COUNT(decimal_conversion_visits);
      detail::DecimalArithmeticStatus conversion_status;
#if defined(PAE_ENABLE_OPERATION_COUNTERS)
      if (g_fail_next_decimal_final_review.exchange(false, std::memory_order_relaxed)) {
        conversion_status = detail::DecimalArithmeticStatus::INTERNAL_ERROR;
      } else
#endif
      {
        conversion_status = ConvertDecode(plan.Conversions()[field.conversion_index], actual,
                                          field.width, actual_logical);
      }
      if (conversion_status == detail::DecimalArithmeticStatus::INTERNAL_ERROR) {
        failed_field_index = field_index;
        return FieldVerificationStatus::INTERNAL_ERROR;
      }
      if (conversion_status != detail::DecimalArithmeticStatus::OK ||
          !detail::DecimalEqual(actual_logical,
                                values[value_indices[field.input_ordinal]].decimal64_value)) {
        failed_field_index = field_index;
        return FieldVerificationStatus::MISMATCH;
      }
    } else
        if (field.value_type == ValueType::INT64) {
      std::int64_t signed_actual = 0;
      const std::int64_t signed_expected =
          field.encode_source == EncodeSource::CONSTANT
              ? field.signed_constant_value
              : values[value_indices[field.input_ordinal]].int64_value;
      if (!InterpretSigned(actual, field.width, signed_actual) ||
          signed_actual != signed_expected) {
        failed_field_index = field_index;
        return FieldVerificationStatus::MISMATCH;
      }
    } else if (actual != expected) {
      failed_field_index = field_index;
      return FieldVerificationStatus::MISMATCH;
    }
  }
  return FieldVerificationStatus::MATCH;
}

}  // namespace pae::protocol_core::codec_internal
