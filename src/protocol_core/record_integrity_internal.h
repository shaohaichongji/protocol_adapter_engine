#pragma once

#include "record_counts_internal.h"

namespace pae::protocol_core::codec_internal {

using protocol_plan::FrozenIntegrityPlan;
using protocol_plan::ComputedLengthScope;
using protocol_plan::FrozenComputedLengthPlan;
using protocol_plan::MessageExecutionPlan;

struct ResolvedIntegrity {
  std::size_t range_offset = 0U;
  std::size_t range_length = 0U;
  std::size_t storage_offset = 0U;
  std::size_t storage_width = 0U;
};

bool ResolvePayloadLength(const MessageExecutionPlan& message, std::size_t frame_size,
                          std::size_t& payload_length) noexcept;

bool ResolveIntegrity(const MessageExecutionPlan& message, std::size_t frame_size,
                      ResolvedIntegrity& resolved) noexcept;

bool IntegrityDescriptorValid(const MessageExecutionPlan& message) noexcept;

bool ComputedLengthDescriptorValid(const MessageExecutionPlan& message) noexcept;

bool ComputedLengthMatches(const MessageExecutionPlan& message, const std::uint8_t* data,
                           std::size_t frame_size,
                           std::uint64_t& actual PAE_OPERATION_COUNTS_PARAMETER) noexcept;

std::uint8_t Sum8(const std::uint8_t* data, std::size_t offset, std::size_t length,
                  bool review PAE_OPERATION_COUNTS_PARAMETER) noexcept;

std::uint32_t Crc(const FrozenIntegrityPlan& integrity, const std::uint8_t* data,
                  std::size_t range_offset, std::size_t range_length,
                  bool review PAE_OPERATION_COUNTS_PARAMETER) noexcept;

bool IntegrityMatches(const MessageExecutionPlan& message, const std::uint8_t* data,
                      std::size_t frame_size PAE_OPERATION_COUNTS_PARAMETER) noexcept;

}  // namespace pae::protocol_core::codec_internal
