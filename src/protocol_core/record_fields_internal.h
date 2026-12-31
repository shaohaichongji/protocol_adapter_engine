#pragma once

#include <atomic>

#include "record_counts_internal.h"
#include "decimal_conversion_internal.h"

namespace pae::protocol_core::codec_internal {

using protocol_plan::EncodeSource;
using protocol_plan::FieldExecutionPlan;
using protocol_plan::MessageExecutionPlan;
using protocol_plan::PlanBundle;
using protocol_plan::UnknownEnumPolicy;
using protocol_plan::ValueType;
using protocol_plan::WireCodec;

#if defined(PAE_ENABLE_OPERATION_COUNTERS)
extern std::atomic<bool> g_fail_next_decimal_conversion;
extern std::atomic<bool> g_fail_next_decimal_final_review;
#endif

enum class FieldVerificationStatus {
  MATCH,
  MISMATCH,
  INTERNAL_ERROR,
};
std::size_t FindEnumEntry(const MessageExecutionPlan& message, const FieldExecutionPlan& field,
                          std::uint64_t raw_value PAE_OPERATION_COUNTS_PARAMETER) noexcept;

LogicalValueKind GetLogicalValueKind(ValueType value_type) noexcept;

bool HasConversion(const FieldExecutionPlan& field) noexcept;

ConversionError ToConversionError(detail::DecimalArithmeticStatus status) noexcept;

CodecStatus ToCodecStatus(detail::DecimalArithmeticStatus status) noexcept;

bool ConversionPlanValid(const PlanBundle& plan, const FieldExecutionPlan& field) noexcept;

detail::DecimalArithmeticStatus ConvertDecode(
    const protocol_plan::LinearConversionDescriptor& conversion, std::uint64_t raw,
    std::size_t width, Decimal64& logical) noexcept;

CodecStatus PrepareEncodeInputs(const PlanBundle& plan, const MessageExecutionPlan& message,
                                std::size_t message_index, const EncodeFieldValue* values,
                                std::size_t value_count, std::vector<std::size_t>& value_indices,
                                std::vector<std::uint64_t>& present_words,
                                std::vector<std::uint64_t>& conversion_raw_values,
                                EncodeResult& result PAE_OPERATION_COUNTS_PARAMETER) noexcept;

void WriteFixedBytes(const MessageExecutionPlan& message,
                     std::uint8_t* output PAE_OPERATION_COUNTS_PARAMETER) noexcept;

bool WriteFields(const MessageExecutionPlan& message, const EncodeFieldValue* values,
                 const std::vector<std::size_t>& value_indices,
                 const std::vector<std::uint64_t>& conversion_raw_values,
                 std::vector<std::uint64_t>& container_values,
                 std::uint8_t* output PAE_OPERATION_COUNTS_PARAMETER) noexcept;

FieldVerificationStatus VerifyFields(
    const MessageExecutionPlan& message, const EncodeFieldValue* values,
    const std::vector<std::size_t>& value_indices,
    const PlanBundle& plan, const std::vector<std::uint64_t>& conversion_raw_values,
    const std::uint8_t* output, std::size_t frame_size,
    std::size_t& failed_field_index PAE_OPERATION_COUNTS_PARAMETER) noexcept;

}  // namespace pae::protocol_core::codec_internal
