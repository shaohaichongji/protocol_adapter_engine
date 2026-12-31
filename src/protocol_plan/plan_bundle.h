#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "frozen_storage.h"
#include "plan_memory.h"
#include "plan_types.h"

namespace pae::protocol_plan {

class PlanBuilder;

// Mutable compiler/test transfer objects. Frozen PlanBundle storage uses the Frozen* types below.

struct FramingPlan {
  std::string id;
  InputKind input_kind = InputKind::COMPLETE_RECORD;
  FramingStrategy strategy = FramingStrategy::COMPLETE_RECORD;
  std::uint64_t frame_length_bytes = 0U;
  std::vector<std::uint8_t> sync_bytes;
  std::vector<std::size_t> sync_prefix_table;
  std::uint64_t length_field_offset = 0U;
  std::uint64_t length_field_width = 0U;
  ByteOrder length_field_byte_order = ByteOrder::NOT_APPLICABLE;
  std::uint64_t minimum_frame_length = 0U;
  std::uint64_t maximum_frame_length = 0U;
};

struct MatcherPlan {
  MatcherKind kind = MatcherKind::FRAME_LENGTH_EQUALS;
  std::uint64_t length_bytes = 0U;
  std::uint64_t byte_offset = 0U;
  std::vector<std::uint8_t> bytes;
};

struct EnumEntryPlan {
  std::string id;
  std::uint64_t raw_value = 0U;
};

struct FieldPlan {
  std::string id;
  ValueType value_type = ValueType::UINT64;
  WireCodec wire_codec = WireCodec::UNSIGNED_INTEGER;
  std::uint64_t byte_offset = 0U;
  std::uint64_t byte_width = 0U;
  ByteOrder byte_order = ByteOrder::NOT_APPLICABLE;
  EncodeSource encode_source = EncodeSource::INPUT;
  std::optional<std::uint64_t> constant_value;
  UnknownEnumPolicy unknown_enum_policy = UnknownEnumPolicy::REJECT;
  std::vector<EnumEntryPlan> enum_entries;
  std::size_t bit_container_index = static_cast<std::size_t>(-1);
  std::uint64_t bit_offset = 0U;
  std::uint64_t bit_width = 0U;
  std::optional<std::int64_t> signed_constant_value;
  std::size_t conversion_index = static_cast<std::size_t>(-1);
  std::uint64_t text_min_length = 0U;
  std::uint64_t text_max_length = 0U;
  std::uint64_t allowed_ascii_low = 0U;
  std::uint64_t allowed_ascii_high = 0U;
};

struct TextSegmentPlan {
  TextSegmentKind kind = TextSegmentKind::LITERAL;
  std::vector<std::uint8_t> literal;
  std::vector<std::size_t> prefix_table;
  std::size_t field_index = static_cast<std::size_t>(-1);
};

struct TextActionPlan {
  std::vector<TextSegmentPlan> segments;
  std::uint64_t min_record_length = 0U;
  std::uint64_t max_record_length = 0U;
};

struct AsciiTextPlan {
  std::optional<TextActionPlan> decode;
  std::optional<TextActionPlan> encode;
};

struct BitContainerPlan {
  std::string id;
  std::uint64_t byte_offset = 0U;
  std::uint64_t byte_width = 0U;
  ByteOrder byte_order = ByteOrder::NOT_APPLICABLE;
  BitNumbering bit_numbering = BitNumbering::LSB0;
  std::uint64_t base_value = 0U;
};

struct IntegrityPlan {
  IntegrityAlgorithm algorithm = IntegrityAlgorithm::SUM8;
  std::uint64_t range_offset = 0U;
  std::uint64_t range_length = 0U;
  std::uint64_t storage_offset = 0U;
  bool range_ends_at_payload = false;
  bool storage_at_payload_end = false;
  std::uint8_t crc_width = 0U;
  std::uint32_t crc_polynomial = 0U;
  std::uint32_t crc_initial_value = 0U;
  std::uint32_t crc_xor_output = 0U;
  bool crc_reflect_input = false;
  bool crc_reflect_output = false;
  ByteOrder storage_byte_order = ByteOrder::NOT_APPLICABLE;
};

struct BoundedPayloadPlan {
  std::size_t payload_field_index = static_cast<std::size_t>(-1);
  std::uint64_t header_length = 0U;
  std::uint64_t min_payload_length = 0U;
  std::uint64_t max_payload_length = 0U;
  std::uint64_t trailer_length = 0U;
  std::uint64_t min_frame_length = 0U;
  std::uint64_t max_frame_length = 0U;
};

struct ComputedLengthPlan {
  std::size_t field_index = static_cast<std::size_t>(-1);
  std::uint64_t storage_offset = 0U;
  std::uint64_t storage_width = 0U;
  ByteOrder byte_order = ByteOrder::NOT_APPLICABLE;
  ComputedLengthScope scope = ComputedLengthScope::FRAME;
  std::uint64_t range_offset = 0U;
  std::uint64_t range_length = 0U;
  std::uint64_t expected_value = 0U;
};

struct MessagePlan {
  std::string id;
  std::string direction_id;
  std::uint64_t frame_length_bytes = 0U;
  std::vector<MatcherPlan> matchers;
  std::vector<BitContainerPlan> bit_containers;
  std::optional<IntegrityPlan> integrity;
  std::optional<BoundedPayloadPlan> bounded_payload;
  std::optional<ComputedLengthPlan> computed_length;
  std::vector<FieldPlan> fields;
  std::optional<AsciiTextPlan> ascii_text;
};

struct PipelinePlan {
  std::string id;
  std::string direction_id;
  std::size_t framing_profile_index = 0U;
  std::vector<std::size_t> message_indices;
};

struct FrozenFramingPlan {
  FrozenString id;
  InputKind input_kind = InputKind::COMPLETE_RECORD;
  FramingStrategy strategy = FramingStrategy::COMPLETE_RECORD;
  std::uint64_t frame_length_bytes = 0U;
  FrozenArray<std::uint8_t> sync_bytes;
  FrozenArray<std::size_t> sync_prefix_table;
  std::uint64_t length_field_offset = 0U;
  std::uint64_t length_field_width = 0U;
  ByteOrder length_field_byte_order = ByteOrder::NOT_APPLICABLE;
  std::uint64_t minimum_frame_length = 0U;
  std::uint64_t maximum_frame_length = 0U;
};

struct FrozenMatcherPlan {
  MatcherKind kind = MatcherKind::FRAME_LENGTH_EQUALS;
  std::uint64_t length_bytes = 0U;
  std::uint64_t byte_offset = 0U;
  FrozenArray<std::uint8_t> bytes;
};

struct FrozenEnumEntryPlan {
  FrozenString id;
  std::uint64_t raw_value = 0U;
};

struct FrozenFieldPlan {
  FrozenString id;
  ValueType value_type = ValueType::UINT64;
  WireCodec wire_codec = WireCodec::UNSIGNED_INTEGER;
  std::uint64_t byte_offset = 0U;
  std::uint64_t byte_width = 0U;
  ByteOrder byte_order = ByteOrder::NOT_APPLICABLE;
  EncodeSource encode_source = EncodeSource::INPUT;
  std::optional<std::uint64_t> constant_value;
  UnknownEnumPolicy unknown_enum_policy = UnknownEnumPolicy::REJECT;
  FrozenArray<FrozenEnumEntryPlan> enum_entries;
  std::size_t bit_container_index = static_cast<std::size_t>(-1);
  std::uint64_t bit_offset = 0U;
  std::uint64_t bit_width = 0U;
  std::optional<std::int64_t> signed_constant_value;
  std::size_t conversion_index = static_cast<std::size_t>(-1);
  std::uint64_t text_min_length = 0U;
  std::uint64_t text_max_length = 0U;
  std::uint64_t allowed_ascii_low = 0U;
  std::uint64_t allowed_ascii_high = 0U;
};

struct FrozenBitContainerPlan {
  FrozenString id;
  std::uint64_t byte_offset = 0U;
  std::uint64_t byte_width = 0U;
  ByteOrder byte_order = ByteOrder::NOT_APPLICABLE;
  BitNumbering bit_numbering = BitNumbering::LSB0;
  std::uint64_t base_value = 0U;
};

struct FrozenIntegrityPlan {
  IntegrityAlgorithm algorithm = IntegrityAlgorithm::SUM8;
  std::uint64_t range_offset = 0U;
  std::uint64_t range_length = 0U;
  std::uint64_t storage_offset = 0U;
  bool range_ends_at_payload = false;
  bool storage_at_payload_end = false;
  std::uint8_t crc_width = 0U;
  std::uint32_t crc_polynomial = 0U;
  std::uint32_t crc_initial_value = 0U;
  std::uint32_t crc_xor_output = 0U;
  bool crc_reflect_input = false;
  bool crc_reflect_output = false;
  ByteOrder storage_byte_order = ByteOrder::NOT_APPLICABLE;
};

using FrozenBoundedPayloadPlan = BoundedPayloadPlan;

using FrozenComputedLengthPlan = ComputedLengthPlan;

struct FrozenMessagePlan {
  FrozenString id;
  FrozenString direction_id;
  std::uint64_t frame_length_bytes = 0U;
  FrozenArray<FrozenMatcherPlan> matchers;
  FrozenArray<FrozenBitContainerPlan> bit_containers;
  std::optional<FrozenIntegrityPlan> integrity;
  std::optional<FrozenBoundedPayloadPlan> bounded_payload;
  std::optional<FrozenComputedLengthPlan> computed_length;
  FrozenArray<FrozenFieldPlan> fields;
};

struct BitContainerExecutionPlan {
  std::size_t offset = 0U;
  std::size_t width = 0U;
  ByteOrder byte_order = ByteOrder::NOT_APPLICABLE;
  std::uint64_t base_value = 0U;
};

struct FrozenPipelinePlan {
  FrozenString id;
  FrozenString direction_id;
  std::size_t framing_profile_index = 0U;
  FrozenArray<std::size_t> message_indices;
};

struct FixedByteExecutionPlan {
  std::size_t offset = 0U;
  std::uint8_t value = 0U;
};

struct EnumLookupExecutionPlan {
  std::uint64_t raw_value = 0U;
  std::size_t entry_index = 0U;
};

struct FieldExecutionPlan {
  std::size_t offset = 0U;
  std::size_t width = 0U;
  std::size_t input_ordinal = 0U;
  ValueType value_type = ValueType::UINT64;
  ByteOrder byte_order = ByteOrder::NOT_APPLICABLE;
  EncodeSource encode_source = EncodeSource::INPUT;
  bool has_constant = false;
  std::uint64_t constant_value = 0U;
  UnknownEnumPolicy unknown_enum_policy = UnknownEnumPolicy::REJECT;
  std::size_t enum_values_begin = 0U;
  std::size_t enum_values_count = 0U;
  std::size_t enum_lookup_begin = 0U;
  std::size_t enum_lookup_count = 0U;
  std::size_t bit_container_index = static_cast<std::size_t>(-1);
  std::uint64_t bit_mask = 0U;
  std::uint8_t bit_shift = 0U;
  std::uint8_t bit_width = 0U;
  std::int64_t signed_constant_value = 0;
  std::size_t conversion_index = static_cast<std::size_t>(-1);
  std::size_t conversion_slot = static_cast<std::size_t>(-1);
  std::size_t text_min_length = 0U;
  std::size_t text_max_length = 0U;
  std::uint64_t allowed_ascii_low = 0U;
  std::uint64_t allowed_ascii_high = 0U;
  bool text_encode_input = false;
};

struct TextSegmentExecutionPlan {
  TextSegmentKind kind = TextSegmentKind::LITERAL;
  FrozenArray<std::uint8_t> literal;
  FrozenArray<std::size_t> prefix_table;
  std::size_t field_index = static_cast<std::size_t>(-1);
};

struct TextActionExecutionPlan {
  FrozenArray<TextSegmentExecutionPlan> segments;
  std::size_t min_record_length = 0U;
  std::size_t max_record_length = 0U;
};

struct MessageExecutionPlan {
  std::size_t frame_size = 0U;
  std::size_t required_input_count = 0U;
  std::optional<FrozenIntegrityPlan> integrity;
  std::optional<FrozenBoundedPayloadPlan> bounded_payload;
  std::optional<FrozenComputedLengthPlan> computed_length;
  FrozenArray<FixedByteExecutionPlan> fixed_bytes;
  FrozenArray<BitContainerExecutionPlan> bit_containers;
  FrozenArray<FieldExecutionPlan> fields;
  FrozenArray<std::uint64_t> enum_raw_values;
  FrozenArray<EnumLookupExecutionPlan> enum_lookup_entries;
  std::optional<TextActionExecutionPlan> text_decode;
  std::optional<TextActionExecutionPlan> text_encode;
  std::size_t text_decode_field_count = 0U;
};

struct CandidateGroupExecutionPlan {
  std::size_t frame_size = 0U;
  FrozenArray<std::size_t> message_indices;
};

struct PipelineExecutionPlan {
  std::size_t framing_profile_index = 0U;
  FrozenArray<std::uint64_t> allowed_message_words;
  FrozenArray<CandidateGroupExecutionPlan> candidate_groups;
  FrozenArray<std::size_t> variable_message_indices;
  FrozenArray<std::size_t> text_message_indices;
};

struct ExecutionResourceLayout {
  std::size_t max_fields_per_message = 0U;
  std::size_t max_input_fields_per_message = 0U;
  std::size_t encode_value_index_count = 0U;
  std::size_t encode_presence_word_count = 0U;
  std::size_t bit_container_value_count = 0U;
  std::size_t conversion_value_count = 0U;
  std::size_t estimated_workspace_bytes = 0U;
};

class PlanBundle final {
 public:
  PlanBundle(const PlanBundle&) = delete;
  PlanBundle& operator=(const PlanBundle&) = delete;
  PlanBundle(PlanBundle&&) noexcept = delete;
  PlanBundle& operator=(PlanBundle&&) noexcept = delete;
  ~PlanBundle() = default;

  std::string_view SchemaVersion() const noexcept;
  std::string_view ProtocolId() const noexcept;
  std::string_view ProtocolVersion() const noexcept;
  ResourceProfile GetResourceProfile() const noexcept;
  const ResourceRequirements& GetResourceRequirements() const noexcept;
  const FrozenArray<FrozenFramingPlan>& FramingProfiles() const noexcept;
  const FrozenArray<FrozenPipelinePlan>& Pipelines() const noexcept;
  const FrozenArray<FrozenMessagePlan>& Messages() const noexcept;
  const FrozenArray<LinearConversionDescriptor>& Conversions() const noexcept;
  const ExecutionResourceLayout& GetExecutionResourceLayout() const noexcept;
  const FrozenArray<MessageExecutionPlan>& MessageExecutionPlans() const noexcept;
  const FrozenArray<PipelineExecutionPlan>& PipelineExecutionPlans() const noexcept;
  const PlanMemoryReport& GetPlanMemoryReport() const noexcept;

 private:
  friend class PlanBuilder;
  friend class PlanOwner;

  PlanBundle(FrozenString schema_version, FrozenString protocol_id, FrozenString protocol_version,
             ResourceProfile resource_profile, ResourceRequirements resource_requirements,
             FrozenArray<FrozenFramingPlan> framing_profiles,
             FrozenArray<FrozenPipelinePlan> pipelines, FrozenArray<FrozenMessagePlan> messages,
             FrozenArray<LinearConversionDescriptor> conversions,
             ExecutionResourceLayout execution_resource_layout,
             FrozenArray<MessageExecutionPlan> message_execution_plans,
             FrozenArray<PipelineExecutionPlan> pipeline_execution_plans,
             PlanMemoryReport memory_report) noexcept;

  FrozenString schema_version_;
  FrozenString protocol_id_;
  FrozenString protocol_version_;
  ResourceProfile resource_profile_ = ResourceProfile::DESKTOP;
  ResourceRequirements resource_requirements_;
  FrozenArray<FrozenFramingPlan> framing_profiles_;
  FrozenArray<FrozenPipelinePlan> pipelines_;
  FrozenArray<FrozenMessagePlan> messages_;
  FrozenArray<LinearConversionDescriptor> conversions_;
  ExecutionResourceLayout execution_resource_layout_;
  FrozenArray<MessageExecutionPlan> message_execution_plans_;
  FrozenArray<PipelineExecutionPlan> pipeline_execution_plans_;
  PlanMemoryReport memory_report_;
};

}  // namespace pae::protocol_plan
