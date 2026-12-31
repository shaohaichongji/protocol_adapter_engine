#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "../../src/config_compiler/validation_pipeline_internal.h"
#include "../../src/protocol_plan/plan_builder.h"
#include "config_compiler.h"
#include "plan_builder_test_peer.h"

namespace {

using pae::config_compiler::BitContainerIr;
using pae::config_compiler::BudgetedSchemaIr;
using pae::config_compiler::CompileDiagnostic;
using pae::config_compiler::CompileError;
using pae::config_compiler::CompileJsonToPlan;
using pae::config_compiler::CompileResult;
using pae::config_compiler::CompileStage;
using pae::config_compiler::DomainValidationResult;
using pae::config_compiler::DomainValidator;
using pae::config_compiler::EncodeIr;
using pae::config_compiler::FieldIr;
using pae::config_compiler::FramingProfileIr;
using pae::config_compiler::FreezeBudgetedPlanDraft;
using pae::config_compiler::MakeDeterministicPlanSnapshot;
#if defined(PAE_ENABLE_SCHEMA_V05_COMPILER)
using pae::config_compiler::LinearConversionIr;
#endif

using pae::config_compiler::MatcherClauseIr;
using pae::config_compiler::MatcherKind;
using pae::config_compiler::MessageIr;
using pae::config_compiler::PipelineIr;
using pae::config_compiler::PlanDraftAssembler;
using pae::config_compiler::PlanDraftAssemblyResult;
using pae::config_compiler::ResourceBudgetResult;
using pae::config_compiler::ResourceBudgetValidator;
using pae::config_compiler::ResourceKind;
using pae::config_compiler::SchemaIr;
using pae::config_compiler::ValidatedSchemaIr;
using pae::config_compiler::ValueType;
using pae::config_compiler::WireIr;
#if defined(PAE_ENABLE_SCHEMA_V10_ASCII_TEXT_CODEC)
using pae::config_compiler::AsciiTextLayoutIr;
using pae::config_compiler::TextActionIr;
using pae::config_compiler::TextSegmentIr;
#endif
using pae::protocol_plan::BitNumbering;
using pae::protocol_plan::BudgetedPlanDraft;
using pae::protocol_plan::ByteOrder;
using pae::protocol_plan::EncodeSource;
#if defined(PAE_ENABLE_SCHEMA_V09_STREAM_FRAMING)
using pae::protocol_plan::FramingStrategy;
#endif
using pae::protocol_plan::InputKind;
using pae::protocol_plan::PlanBuildDiagnostic;
using pae::protocol_plan::PlanBuilder;
using pae::protocol_plan::PlanBuildError;
using pae::protocol_plan::PlanBuildResult;
using pae::protocol_plan::PlanBundle;
using pae::protocol_plan::PlanMemoryReport;
using pae::protocol_plan::ResourceProfile;
using pae::protocol_plan::WireCodec;
#if defined(PAE_ENABLE_SCHEMA_V10_ASCII_TEXT_CODEC)
using pae::protocol_plan::TextSegmentKind;
#endif

static_assert(!std::is_copy_constructible_v<PlanBundle>);
static_assert(!std::is_copy_assignable_v<PlanBundle>);
static_assert(!std::is_move_constructible_v<PlanBundle>);
static_assert(!std::is_move_assignable_v<PlanBundle>);
static_assert(!std::is_default_constructible_v<ValidatedSchemaIr>);
static_assert(!std::is_copy_constructible_v<ValidatedSchemaIr>);
static_assert(std::is_move_constructible_v<ValidatedSchemaIr>);
static_assert(!std::is_default_constructible_v<BudgetedSchemaIr>);
static_assert(!std::is_copy_constructible_v<BudgetedSchemaIr>);
static_assert(std::is_move_constructible_v<BudgetedSchemaIr>);
static_assert(!std::is_default_constructible_v<BudgetedPlanDraft>);
static_assert(!std::is_copy_constructible_v<BudgetedPlanDraft>);
static_assert(std::is_move_constructible_v<BudgetedPlanDraft>);
static_assert(!std::is_default_constructible_v<DomainValidationResult>);
static_assert(!std::is_copy_constructible_v<DomainValidationResult>);
static_assert(!std::is_default_constructible_v<ResourceBudgetResult>);
static_assert(!std::is_copy_constructible_v<ResourceBudgetResult>);
static_assert(!std::is_default_constructible_v<PlanDraftAssemblyResult>);
static_assert(!std::is_copy_constructible_v<PlanDraftAssemblyResult>);
static_assert(!std::is_default_constructible_v<PlanBuildResult>);
static_assert(!std::is_copy_constructible_v<PlanBuildResult>);
static_assert(!std::is_default_constructible_v<CompileResult>);
static_assert(!std::is_copy_constructible_v<CompileResult>);

std::string_view ToString(CompileStage value) noexcept {
  switch (value) {
    case CompileStage::INPUT_PROFILE:
      return "INPUT_PROFILE";
    case CompileStage::JSON_SYNTAX:
      return "JSON_SYNTAX";
    case CompileStage::JSON_RESOURCE:
      return "JSON_RESOURCE";
    case CompileStage::STRUCTURAL:
      return "STRUCTURAL";
    case CompileStage::DOMAIN_VALIDATION:
      return "DOMAIN_VALIDATION";
    case CompileStage::RESOURCE_BUDGET:
      return "RESOURCE_BUDGET";
    case CompileStage::PLAN_BUILD:
      return "PLAN_BUILD";
    case CompileStage::INTERNAL:
      return "INTERNAL";
  }
  return "UNKNOWN_STAGE";
}

std::string_view ToString(CompileError value) noexcept {
  switch (value) {
    case CompileError::NONE:
      return "NONE";
    case CompileError::EMPTY_INPUT:
      return "EMPTY_INPUT";
    case CompileError::INPUT_LIMIT_EXCEEDED:
      return "INPUT_LIMIT_EXCEEDED";
    case CompileError::UTF8_BOM_NOT_ALLOWED:
      return "UTF8_BOM_NOT_ALLOWED";
    case CompileError::INVALID_UTF8:
      return "INVALID_UTF8";
    case CompileError::INVALID_UNICODE_ESCAPE:
      return "INVALID_UNICODE_ESCAPE";
    case CompileError::NESTING_DEPTH_LIMIT_EXCEEDED:
      return "NESTING_DEPTH_LIMIT_EXCEEDED";
    case CompileError::JSON_SYNTAX_ERROR:
      return "JSON_SYNTAX_ERROR";
    case CompileError::JSON_ALLOCATION_FAILED:
      return "JSON_ALLOCATION_FAILED";
    case CompileError::JSON_PARSER_MEMORY_LIMIT_EXCEEDED:
      return "JSON_PARSER_MEMORY_LIMIT_EXCEEDED";
    case CompileError::JSON_NODE_LIMIT_EXCEEDED:
      return "JSON_NODE_LIMIT_EXCEEDED";
    case CompileError::OBJECT_MEMBER_LIMIT_EXCEEDED:
      return "OBJECT_MEMBER_LIMIT_EXCEEDED";
    case CompileError::ARRAY_ELEMENT_LIMIT_EXCEEDED:
      return "ARRAY_ELEMENT_LIMIT_EXCEEDED";
    case CompileError::STRING_LIMIT_EXCEEDED:
      return "STRING_LIMIT_EXCEEDED";
    case CompileError::DECODED_STRING_BUDGET_EXCEEDED:
      return "DECODED_STRING_BUDGET_EXCEEDED";
    case CompileError::NUMBER_TOKEN_LIMIT_EXCEEDED:
      return "NUMBER_TOKEN_LIMIT_EXCEEDED";
    case CompileError::DUPLICATE_KEY:
      return "DUPLICATE_KEY";
    case CompileError::ROOT_MUST_BE_OBJECT:
      return "ROOT_MUST_BE_OBJECT";
    case CompileError::MISSING_PROPERTY:
      return "MISSING_PROPERTY";
    case CompileError::UNKNOWN_PROPERTY:
      return "UNKNOWN_PROPERTY";
    case CompileError::TYPE_MISMATCH:
      return "TYPE_MISMATCH";
    case CompileError::INVALID_STRING_LENGTH:
      return "INVALID_STRING_LENGTH";
    case CompileError::INVALID_ID:
      return "INVALID_ID";
    case CompileError::INVALID_ENUM_VALUE:
      return "INVALID_ENUM_VALUE";
    case CompileError::INTEGER_NOT_EXACT:
      return "INTEGER_NOT_EXACT";
    case CompileError::INTEGER_OUT_OF_RANGE:
      return "INTEGER_OUT_OF_RANGE";
    case CompileError::INVALID_HEX_BYTES:
      return "INVALID_HEX_BYTES";
    case CompileError::EMPTY_ARRAY:
      return "EMPTY_ARRAY";
    case CompileError::UNSUPPORTED_FEATURE:
      return "UNSUPPORTED_FEATURE";
    case CompileError::DUPLICATE_ID:
      return "DUPLICATE_ID";
    case CompileError::DUPLICATE_REFERENCE:
      return "DUPLICATE_REFERENCE";
    case CompileError::UNKNOWN_REFERENCE:
      return "UNKNOWN_REFERENCE";
    case CompileError::DIRECTION_MISMATCH:
      return "DIRECTION_MISMATCH";
    case CompileError::FIELD_OUT_OF_BOUNDS:
      return "FIELD_OUT_OF_BOUNDS";
    case CompileError::FIELD_OVERLAP:
      return "FIELD_OVERLAP";
    case CompileError::FRAME_NOT_FULLY_DEFINED:
      return "FRAME_NOT_FULLY_DEFINED";
    case CompileError::VALUE_NOT_REPRESENTABLE:
      return "VALUE_NOT_REPRESENTABLE";
    case CompileError::MATCHER_OUT_OF_BOUNDS:
      return "MATCHER_OUT_OF_BOUNDS";
    case CompileError::MATCHER_CONFLICT:
      return "MATCHER_CONFLICT";
    case CompileError::AMBIGUOUS_MATCHER:
      return "AMBIGUOUS_MATCHER";
    case CompileError::RESOURCE_LIMIT_EXCEEDED:
      return "RESOURCE_LIMIT_EXCEEDED";
    case CompileError::COMPILER_ALLOCATION_FAILED:
      return "COMPILER_ALLOCATION_FAILED";
    case CompileError::INTERNAL_CONTRACT_VIOLATION:
      return "INTERNAL_CONTRACT_VIOLATION";
  }
  return "UNKNOWN_ERROR";
}

class TestRunner final {
 public:
#if defined(PAE_ENABLE_SCHEMA_V05_COMPILER)
#if defined(PAE_ENABLE_SCHEMA_V06_CRC_COMPILER)
#if defined(PAE_ENABLE_SCHEMA_V07_LENGTH_COMPILER)
  static constexpr std::size_t kExpectedCaseCount = 88U
#if defined(PAE_ENABLE_SCHEMA_V08_VARIABLE_COMPILER)
                                                    + 11U
#endif
#if defined(PAE_ENABLE_SCHEMA_V09_STREAM_FRAMING)
                                                    + 13U
#endif
#if defined(PAE_ENABLE_SCHEMA_V10_ASCII_TEXT_CODEC)
                                                    + 5U
#if defined(PAE_ENABLE_SCHEMA_V11_ASCII_STREAM_FRAMING)
                                                    + 5U
#endif
#endif
      ;
#else
  static constexpr std::size_t kExpectedCaseCount = 84U;
#endif
#else
  static constexpr std::size_t kExpectedCaseCount = 80U;
#endif
#else
  static constexpr std::size_t kExpectedCaseCount = 49U;
#endif

  void Pass(std::string_view case_id) {
    ++passed_;
    std::cout << "PASS case=" << case_id << '\n';
  }

  void Fail(std::string_view case_id, std::string_view reason) {
    ++failed_;
    std::cerr << "FAIL case=" << case_id << " reason=" << reason << '\n';
  }

  int Finish() const {
    const bool gate_passed = failed_ == 0U && passed_ == kExpectedCaseCount;
    std::cout << "CONFIG_COMPILER_TEST_SUMMARY passed=" << passed_ << " failed=" << failed_
              << " expected=" << kExpectedCaseCount << " gate=" << (gate_passed ? "PASS" : "FAIL")
              << '\n';
    return gate_passed ? 0 : 1;
  }

 private:
  std::size_t passed_ = 0U;
  std::size_t failed_ = 0U;
};

SchemaIr MakeCapabilityContractSchema() {
  SchemaIr schema;
  schema.schema_version = "0.1";
  schema.protocol_id = "capability_contract";
  schema.protocol_version = "1";
  schema.display_name = "Capability contract";
  schema.source_ref = "SYNTHETIC_FROM_SCRATCH:capability_contract";
  schema.resource_profile = ResourceProfile::DESKTOP;

  FramingProfileIr framing;
  framing.id = "complete_record";
  framing.display_name = "Complete record";
  framing.source_ref = "SYNTHETIC_FROM_SCRATCH:capability_contract#framing";
  framing.input_kind = InputKind::COMPLETE_RECORD;
  framing.origin.json_pointer = "/framing_profiles/0";
  schema.framing_profiles.push_back(std::move(framing));

  PipelineIr pipeline;
  pipeline.id = "capability_pipeline";
  pipeline.display_name = "Capability pipeline";
  pipeline.source_ref = "SYNTHETIC_FROM_SCRATCH:capability_contract#pipeline";
  pipeline.direction_id = "capability_direction";
  pipeline.input_framing_profile_id = "complete_record";
  pipeline.message_ids.push_back("capability_message");
  pipeline.origin.json_pointer = "/pipelines/0";
  schema.pipelines.push_back(std::move(pipeline));

  MessageIr message;
  message.id = "capability_message";
  message.display_name = "Capability message";
  message.source_ref = "SYNTHETIC_FROM_SCRATCH:capability_contract#message";
  message.direction_id = "capability_direction";
  message.frame_length_bytes = 2U;
  message.origin.json_pointer = "/messages/0";

  MatcherClauseIr length_matcher;
  length_matcher.kind = MatcherKind::FRAME_LENGTH_EQUALS;
  length_matcher.length_bytes = 2U;
  length_matcher.origin.json_pointer = "/messages/0/matcher/all/0";
  message.matcher_clauses.push_back(std::move(length_matcher));

  MatcherClauseIr fixed_matcher;
  fixed_matcher.kind = MatcherKind::FIXED_BYTES;
  fixed_matcher.byte_offset = 0U;
  fixed_matcher.bytes.push_back(0xA5U);
  fixed_matcher.origin.json_pointer = "/messages/0/matcher/all/1";
  message.matcher_clauses.push_back(std::move(fixed_matcher));

  FieldIr prefix;
  prefix.id = "prefix";
  prefix.display_name = "Prefix";
  prefix.source_ref = "SYNTHETIC_FROM_SCRATCH:capability_contract#prefix";
  prefix.value_type = ValueType::UINT64;
  prefix.wire = WireIr{WireCodec::UNSIGNED_INTEGER,
                       0U,
                       1U,
                       ByteOrder::NOT_APPLICABLE,
                       {"/messages/0/fields/0/wire"}};
  prefix.encode = EncodeIr{EncodeSource::CONSTANT, 0xA5U, {"/messages/0/fields/0/encode"}};
  prefix.origin.json_pointer = "/messages/0/fields/0";
  message.fields.push_back(std::move(prefix));

  FieldIr value;
  value.id = "value";
  value.display_name = "Value";
  value.source_ref = "SYNTHETIC_FROM_SCRATCH:capability_contract#value";
  value.value_type = ValueType::UINT64;
  value.wire = WireIr{WireCodec::UNSIGNED_INTEGER,
                      1U,
                      1U,
                      ByteOrder::NOT_APPLICABLE,
                      {"/messages/0/fields/1/wire"}};
  value.encode = EncodeIr{EncodeSource::INPUT, std::nullopt, {"/messages/0/fields/1/encode"}};
  value.origin.json_pointer = "/messages/0/fields/1";
  message.fields.push_back(std::move(value));

  schema.messages.push_back(std::move(message));
  return schema;
}

#if defined(PAE_ENABLE_SCHEMA_V10_ASCII_TEXT_CODEC)
SchemaIr MakeAsciiTextContractSchema() {
  SchemaIr schema;
  schema.schema_version = "0.10";
  schema.protocol_id = "ascii_builder_contract";
  schema.protocol_version = "1";
  schema.display_name = "ASCII builder contract";
  schema.source_ref = "SYNTHETIC_FROM_SCRATCH:ascii_builder_contract";
  schema.resource_profile = ResourceProfile::DESKTOP;

  FramingProfileIr framing;
  framing.id = "record";
  framing.display_name = "Record";
  framing.source_ref = "SYNTHETIC_FROM_SCRATCH:ascii_builder_contract#framing";
  framing.input_kind = InputKind::COMPLETE_RECORD;
  framing.origin.json_pointer = "/framing_profiles/0";
  schema.framing_profiles.push_back(std::move(framing));

  PipelineIr pipeline;
  pipeline.id = "text_pipeline";
  pipeline.display_name = "Text pipeline";
  pipeline.source_ref = "SYNTHETIC_FROM_SCRATCH:ascii_builder_contract#pipeline";
  pipeline.direction_id = "text";
  pipeline.input_framing_profile_id = "record";
  pipeline.message_ids.push_back("text_message");
  pipeline.origin.json_pointer = "/pipelines/0";
  schema.pipelines.push_back(std::move(pipeline));

  MessageIr message;
  message.id = "text_message";
  message.display_name = "Text message";
  message.source_ref = "SYNTHETIC_FROM_SCRATCH:ascii_builder_contract#message";
  message.direction_id = "text";
  message.origin.json_pointer = "/messages/0";

  FieldIr field;
  field.id = "value";
  field.display_name = "Value";
  field.source_ref = "SYNTHETIC_FROM_SCRATCH:ascii_builder_contract#value";
  field.value_type = ValueType::BYTES;
  field.wire.codec = WireCodec::ASCII_TEXT;
  field.wire.text_min_length = 1U;
  field.wire.text_max_length = 4U;
  field.wire.origin.json_pointer = "/messages/0/fields/0/wire";
  for (std::uint8_t character = 0x20U; character <= 0x7EU; ++character) {
    if (character < 64U) {
      field.wire.allowed_ascii_low |= std::uint64_t{1U} << character;
    } else {
      field.wire.allowed_ascii_high |= std::uint64_t{1U} << (character - 64U);
    }
  }
  field.encode.source = EncodeSource::INPUT;
  field.encode.origin.json_pointer = "/messages/0/fields/0/encode";
  field.origin.json_pointer = "/messages/0/fields/0";
  message.fields.push_back(std::move(field));

  TextActionIr action;
  TextSegmentIr prefix;
  prefix.kind = TextSegmentKind::LITERAL;
  prefix.literal = {'X', '='};
  prefix.origin.json_pointer = "/messages/0/layout/decode/segments/0";
  action.segments.push_back(std::move(prefix));
  TextSegmentIr value;
  value.kind = TextSegmentKind::FIELD;
  value.field_id = "value";
  value.origin.json_pointer = "/messages/0/layout/decode/segments/1";
  action.segments.push_back(std::move(value));
  TextSegmentIr suffix;
  suffix.kind = TextSegmentKind::LITERAL;
  suffix.literal = {'!'};
  suffix.origin.json_pointer = "/messages/0/layout/decode/segments/2";
  action.segments.push_back(std::move(suffix));
  AsciiTextLayoutIr layout;
  layout.decode = action;
  layout.encode = std::move(action);
  layout.origin.json_pointer = "/messages/0/layout";
  message.ascii_text = std::move(layout);
  schema.messages.push_back(std::move(message));
  return schema;
}
#if defined(PAE_ENABLE_SCHEMA_V11_ASCII_STREAM_FRAMING)
SchemaIr MakeAsciiStreamContractSchema() {
  SchemaIr schema = MakeAsciiTextContractSchema();
  schema.schema_version = "0.11";
  FramingProfileIr& framing = schema.framing_profiles[0];
  framing.id = "ascii_stream";
  framing.input_kind = InputKind::STREAM_CHUNK;
  framing.strategy = FramingStrategy::ASCII_CRLF;
  framing.sync_bytes = {0x0DU, 0x0AU};
  framing.maximum_frame_length = 16U;
  schema.pipelines[0].input_framing_profile_id = "ascii_stream";
  for (auto* action :
       {&*schema.messages[0].ascii_text->decode, &*schema.messages[0].ascii_text->encode}) {
    action->segments.back().literal = {'!', '\r', '\n'};
  }
  return schema;
}
#endif
#endif

std::unique_ptr<BudgetedPlanDraft> AssembleSchemaDraft(SchemaIr schema,
                                                       std::optional<std::size_t> plan_memory_limit,
                                                       CompileDiagnostic& diagnostic) {
  auto validated = DomainValidator::Validate(std::move(schema));
  if (!validated.Succeeded()) {
    diagnostic = *validated.Diagnostic();
    return nullptr;
  }
  auto budgeted = plan_memory_limit.has_value()
                      ? ResourceBudgetValidator::ValidateForTest(
                            std::move(validated).TakeCapability(), *plan_memory_limit)
                      : ResourceBudgetValidator::Validate(std::move(validated).TakeCapability());
  if (!budgeted.Succeeded()) {
    diagnostic = *budgeted.Diagnostic();
    return nullptr;
  }
  auto assembled = PlanDraftAssembler::Assemble(std::move(budgeted).TakeCapability());
  if (!assembled.Succeeded()) {
    diagnostic = *assembled.Diagnostic();
    return nullptr;
  }
  return std::make_unique<BudgetedPlanDraft>(std::move(assembled).TakeCapability());
}

std::unique_ptr<BudgetedPlanDraft> AssembleCapabilityDraft(
    std::optional<std::size_t> plan_memory_limit, CompileDiagnostic& diagnostic) {
  return AssembleSchemaDraft(MakeCapabilityContractSchema(), plan_memory_limit, diagnostic);
}

bool MemoryReportIsAccounted(const PlanMemoryReport& report) noexcept {
  const std::size_t categorized = report.object_bytes + report.string_bytes + report.matcher_bytes +
                                  report.metadata_container_bytes +
                                  report.execution_descriptor_bytes + report.index_bytes +
                                  report.extension_bytes + report.alignment_bytes;
  return report.accounted_total_bytes != 0U && report.accounted_total_bytes == categorized &&
         report.allocation_count != 0U && report.upstream_allocation_count == 1U;
}

void RunPlanMemoryContractCases(TestRunner& runner) {
  CompileDiagnostic diagnostic;
  auto first_draft = AssembleCapabilityDraft(std::nullopt, diagnostic);
  auto second_draft = AssembleCapabilityDraft(std::nullopt, diagnostic);
  if (first_draft == nullptr || second_draft == nullptr) {
    runner.Fail("plan_memory_report_accounting", "could not assemble a validated budgeted draft");
    runner.Fail("plan_memory_budget_exact_boundary", "could not determine exact plan memory");
    runner.Fail("plan_memory_failure_injection_no_leak", "could not determine allocation points");
    runner.Fail("plan_memory_estimate_mismatch", "could not assemble mismatch test draft");
    return;
  }
  PlanBuildResult first = PlanBuilder::Freeze(std::move(*first_draft));
  PlanBuildResult second = PlanBuilder::Freeze(std::move(*second_draft));
  if (!first.Succeeded() || !second.Succeeded()) {
    runner.Fail("plan_memory_report_accounting", "valid budgeted plans did not freeze");
    runner.Fail("plan_memory_budget_exact_boundary", "could not determine exact plan memory");
    runner.Fail("plan_memory_failure_injection_no_leak", "could not determine allocation points");
    runner.Fail("plan_memory_estimate_mismatch", "could not assemble mismatch test draft");
    return;
  }
  const PlanMemoryReport first_report = first.Plan()->GetPlanMemoryReport();
  const PlanMemoryReport second_report = second.Plan()->GetPlanMemoryReport();
  if (MemoryReportIsAccounted(first_report) &&
      pae::protocol_plan::PlanMemoryReportsEqual(first_report, second_report)) {
    runner.Pass("plan_memory_report_accounting");
  } else {
    runner.Fail("plan_memory_report_accounting",
                "category sum, allocation count, or deterministic report contract failed");
  }

  auto exact_validated = DomainValidator::Validate(MakeCapabilityContractSchema());
  auto exact_budgeted = ResourceBudgetValidator::ValidateForTest(
      std::move(exact_validated).TakeCapability(), first_report.accounted_total_bytes);
  auto rejected_validated = DomainValidator::Validate(MakeCapabilityContractSchema());
  auto rejected_budgeted = ResourceBudgetValidator::ValidateForTest(
      std::move(rejected_validated).TakeCapability(), first_report.accounted_total_bytes - 1U);
  const CompileDiagnostic* rejected = rejected_budgeted.Diagnostic();
  if (exact_budgeted.Succeeded() && !rejected_budgeted.Succeeded() && rejected != nullptr &&
      rejected->stage == CompileStage::RESOURCE_BUDGET &&
      rejected->code == CompileError::RESOURCE_LIMIT_EXCEEDED &&
      rejected->resource_kind == ResourceKind::PLAN_ACCOUNTED_MEMORY &&
      rejected->required_bytes == first_report.accounted_total_bytes &&
      rejected->limit_bytes == first_report.accounted_total_bytes - 1U &&
      rejected->resource_profile == ResourceProfile::DESKTOP) {
    runner.Pass("plan_memory_budget_exact_boundary");
  } else {
    runner.Fail("plan_memory_budget_exact_boundary",
                "exact limit was rejected or limit-1 lacked a typed memory diagnostic");
  }

  bool failures_clean = true;
  for (std::size_t ordinal = 1U; ordinal <= first_report.allocation_count + 1U; ++ordinal) {
    CompileDiagnostic loop_diagnostic;
    auto draft = AssembleCapabilityDraft(std::nullopt, loop_diagnostic);
    pae::protocol_plan::test_only::PlanMemoryTestProbe probe;
    if (draft == nullptr) {
      failures_clean = false;
      break;
    }
    PlanBuildResult injected = PlanBuilder::Freeze(
        pae::test_support::ConfigurePlanMemoryFailure(std::move(*draft), ordinal, &probe));
    if (injected.Succeeded() || injected.Diagnostic() == nullptr ||
        injected.Diagnostic()->code != PlanBuildError::ALLOCATION_FAILED ||
        probe.LiveUpstreamBytes() != 0U || probe.LiveUpstreamAllocations() != 0U) {
      failures_clean = false;
      break;
    }
  }
  pae::protocol_plan::test_only::PlanMemoryTestProbe success_probe;
  bool success_lifetime = false;
  {
    CompileDiagnostic success_diagnostic;
    auto draft = AssembleCapabilityDraft(std::nullopt, success_diagnostic);
    if (draft != nullptr) {
      PlanBuildResult succeeded = PlanBuilder::Freeze(
          pae::test_support::ConfigurePlanMemoryFailure(std::move(*draft), 0U, &success_probe));
      success_lifetime = succeeded.Succeeded() &&
                         success_probe.LiveUpstreamBytes() == first_report.accounted_total_bytes &&
                         success_probe.LiveUpstreamAllocations() == 1U;
    }
  }
  success_lifetime = success_lifetime && success_probe.LiveUpstreamBytes() == 0U &&
                     success_probe.LiveUpstreamAllocations() == 0U;
  if (failures_clean && success_lifetime) {
    runner.Pass("plan_memory_failure_injection_no_leak");
  } else {
    runner.Fail("plan_memory_failure_injection_no_leak",
                "an injected allocation point leaked or the success owner lifetime was incorrect");
  }

  CompileDiagnostic mismatch_diagnostic;
  auto mismatch_draft = AssembleCapabilityDraft(std::nullopt, mismatch_diagnostic);
  if (mismatch_draft != nullptr) {
    PlanBuildResult mismatch = PlanBuilder::Freeze(
        pae::test_support::CorruptApprovedPlanMemory(std::move(*mismatch_draft)));
    if (!mismatch.Succeeded() && mismatch.Diagnostic() != nullptr &&
        mismatch.Diagnostic()->code == PlanBuildError::PLAN_MEMORY_ESTIMATE_MISMATCH) {
      runner.Pass("plan_memory_estimate_mismatch");
      return;
    }
  }
  runner.Fail("plan_memory_estimate_mismatch",
              "PlanBuilder accepted a report that differed from the approved budget report");
}

void RunCapabilityStateCase(TestRunner& runner) {
  constexpr std::string_view kCaseId = "capability_single_consumption_internal_violation";
  auto validated = DomainValidator::Validate(MakeCapabilityContractSchema());
  if (!validated.Succeeded()) {
    const auto* diagnostic = validated.Diagnostic();
    runner.Fail(kCaseId,
                diagnostic == nullptr
                    ? "DomainValidator rejected the synthetic capability contract schema"
                    : "DomainValidator rejected the synthetic capability contract schema: " +
                          std::string(ToString(diagnostic->code)) + " at " +
                          diagnostic->json_pointer + " " + diagnostic->detail);
    return;
  }
  ValidatedSchemaIr validated_capability = std::move(validated).TakeCapability();
  auto budgeted = ResourceBudgetValidator::Validate(std::move(validated_capability));
  auto reused_validated = ResourceBudgetValidator::Validate(std::move(validated_capability));
  if (!budgeted.Succeeded()) {
    runner.Fail(kCaseId, "ResourceBudgetValidator rejected a validated synthetic schema");
    return;
  }
  if (reused_validated.Succeeded() || reused_validated.Diagnostic() == nullptr ||
      reused_validated.Diagnostic()->code != CompileError::INTERNAL_CONTRACT_VIOLATION) {
    runner.Fail(kCaseId, "moved-from validated capability was accepted twice");
    return;
  }

  BudgetedSchemaIr budgeted_capability = std::move(budgeted).TakeCapability();
  auto assembled = PlanDraftAssembler::Assemble(std::move(budgeted_capability));
  auto reused_budgeted = PlanDraftAssembler::Assemble(std::move(budgeted_capability));
  if (!assembled.Succeeded()) {
    runner.Fail(kCaseId, "PlanDraftAssembler rejected a budgeted synthetic schema");
    return;
  }
  if (reused_budgeted.Succeeded() || reused_budgeted.Diagnostic() == nullptr ||
      reused_budgeted.Diagnostic()->code != CompileError::INTERNAL_CONTRACT_VIOLATION) {
    runner.Fail(kCaseId, "moved-from budgeted capability was accepted twice");
    return;
  }

  BudgetedPlanDraft original = std::move(assembled).TakeCapability();
  BudgetedPlanDraft consumable = std::move(original);
  const auto moved_from_result = PlanBuilder::Freeze(std::move(original));
  const auto valid_result = PlanBuilder::Freeze(std::move(consumable));
  const bool passed = !moved_from_result.Succeeded() && moved_from_result.Plan() == nullptr &&
                      moved_from_result.Diagnostic() != nullptr &&
                      moved_from_result.Diagnostic()->code == PlanBuildError::INTERNAL_ERROR &&
                      valid_result.Succeeded();
  if (!passed) {
    runner.Fail(kCaseId,
                "moved-from capability was not rejected as an internal contract violation or "
                "the single consumable capability failed");
    return;
  }
  runner.Pass(kCaseId);
}

void RunCorruptedBudgetedDraftCase(TestRunner& runner) {
  constexpr std::string_view kCaseId = "corrupted_budgeted_draft_internal_violation";
  CompileResult result =
      FreezeBudgetedPlanDraft(pae::test_support::MakeCorruptedBudgetedPlanDraft());
  const bool passed = !result.Succeeded() && result.Plan() == nullptr &&
                      result.Diagnostic() != nullptr &&
                      result.Diagnostic()->stage == CompileStage::PLAN_BUILD &&
                      result.Diagnostic()->code == CompileError::INTERNAL_CONTRACT_VIOLATION;
  if (!passed) {
    runner.Fail(kCaseId, "test-only corrupted capability escaped the internal error boundary");
    return;
  }
  runner.Pass(kCaseId);
}

#if !defined(PAE_ENABLE_SCHEMA_V05_COMPILER)
void RunDefaultBuilderV05GateCase(TestRunner& runner) {
  auto draft = pae::test_support::SetDraftSchemaVersion(
      pae::test_support::MakeInt64DraftWithOutOfRangeConstant(), "0.5");
  PlanBuildResult result = PlanBuilder::Freeze(std::move(draft));
  if (result.Succeeded() || result.Diagnostic() == nullptr ||
      result.Diagnostic()->code != PlanBuildError::INVALID_METADATA) {
    runner.Fail("decimal_v05_default_builder_gate", "default PlanBuilder accepted Schema 0.5");
  } else {
    runner.Pass("decimal_v05_default_builder_gate");
  }
}
#endif

void RunPlanBuilderBitfieldDefenseCases(TestRunner& runner) {
  const auto reject_invalid_field = [&runner](std::string_view case_id, BudgetedPlanDraft draft) {
    const auto result = PlanBuilder::Freeze(std::move(draft));
    if (result.Succeeded() || result.Diagnostic() == nullptr ||
        result.Diagnostic()->code != PlanBuildError::INVALID_FIELD_PLAN ||
        result.Diagnostic()->message_index != 0U) {
      runner.Fail(case_id, "PlanBuilder accepted a corrupted bit-container invariant");
      return;
    }
    runner.Pass(case_id);
  };
  reject_invalid_field("bitfield_builder_single_byte_order_defense",
                       pae::test_support::MakeBitfieldDraftWithInvalidByteOrder());
  reject_invalid_field("bitfield_builder_numbering_enum_defense",
                       pae::test_support::MakeBitfieldDraftWithInvalidBitNumbering());
  const auto matcher_result =
      PlanBuilder::Freeze(pae::test_support::MakeBitfieldDraftWithMatcherConflict());
  if (matcher_result.Succeeded() || matcher_result.Diagnostic() == nullptr ||
      matcher_result.Diagnostic()->code != PlanBuildError::INVALID_MATCHER_PLAN ||
      matcher_result.Diagnostic()->message_index != 0U) {
    runner.Fail("bitfield_builder_matcher_conflict_defense",
                "PlanBuilder accepted determined bit container bytes that conflict with Matcher");
  } else {
    runner.Pass("bitfield_builder_matcher_conflict_defense");
  }
  const auto reject_resource_limit = [&runner](std::string_view case_id, BudgetedPlanDraft draft) {
    const auto result = PlanBuilder::Freeze(std::move(draft));
    if (result.Succeeded() || result.Diagnostic() == nullptr ||
        result.Diagnostic()->code != PlanBuildError::RESOURCE_LIMIT_EXCEEDED) {
      runner.Fail(case_id, "PlanBuilder accepted a corrupted bit-container resource count");
      return;
    }
    runner.Pass(case_id);
  };
  reject_resource_limit("bitfield_builder_message_container_limit_defense",
                        pae::test_support::MakeBitfieldDraftWithTooManyMessageContainers());
  reject_resource_limit("bitfield_builder_total_container_limit_defense",
                        pae::test_support::MakeBitfieldDraftWithTooManyTotalContainers());
}

void RunPlanBuilderIntegrityDefenseCases(TestRunner& runner) {
  const auto reject = [&runner](std::string_view case_id, BudgetedPlanDraft draft) {
    const auto result = PlanBuilder::Freeze(std::move(draft));
    if (result.Succeeded() || result.Diagnostic() == nullptr ||
        result.Diagnostic()->code != PlanBuildError::INVALID_MESSAGE_PLAN ||
        result.Diagnostic()->message_index != 0U) {
      runner.Fail(case_id, "PlanBuilder accepted a corrupted SUM8 integrity invariant");
      return;
    }
    runner.Pass(case_id);
  };
  reject("sum8_builder_algorithm_enum_defense",
         pae::test_support::MakeIntegrityDraftWithUnknownAlgorithm());
  reject("sum8_builder_self_inclusion_defense",
         pae::test_support::MakeIntegrityDraftWithSelfIncludedStorage());
  reject("sum8_builder_field_storage_conflict_defense",
         pae::test_support::MakeIntegrityDraftWithFieldStorageConflict());
#if defined(PAE_ENABLE_SCHEMA_V06_CRC_COMPILER)
  reject("crc_builder_width_defense", pae::test_support::MakeCrcDraftWithInvalidWidth());
  reject("crc_builder_polynomial_defense", pae::test_support::MakeCrcDraftWithEvenPolynomial());
  reject("crc_builder_storage_order_defense",
         pae::test_support::MakeCrcDraftWithInvalidStorageOrder());
  reject("crc_builder_schema_generation_defense", pae::test_support::MakeCrcDraftWithOldSchema());
#endif
}

#if defined(PAE_ENABLE_SCHEMA_V07_LENGTH_COMPILER)
void RunPlanBuilderLengthDefenseCases(TestRunner& runner) {
  const auto reject_message = [&runner](std::string_view case_id, BudgetedPlanDraft draft) {
    const auto result = PlanBuilder::Freeze(std::move(draft));
    if (result.Succeeded() || result.Diagnostic() == nullptr ||
        result.Diagnostic()->code != PlanBuildError::INVALID_MESSAGE_PLAN ||
        result.Diagnostic()->message_index != 0U) {
      runner.Fail(case_id, "PlanBuilder accepted a corrupted computed-length descriptor");
      return;
    }
    runner.Pass(case_id);
  };
  reject_message("length_builder_expected_value_rederivation_defense",
                 pae::test_support::MakeLengthDraftWithIncorrectExpectedValue());
  reject_message("length_builder_scope_enum_defense",
                 pae::test_support::MakeLengthDraftWithInvalidScope());
  reject_message("length_builder_schema_generation_defense",
                 pae::test_support::MakeLengthDraftWithOldSchema());

  const auto resource_result =
      PlanBuilder::Freeze(pae::test_support::MakeLengthDraftWithResourceCountMismatch());
  if (resource_result.Succeeded() || resource_result.Diagnostic() == nullptr ||
      resource_result.Diagnostic()->code != PlanBuildError::RESOURCE_REQUIREMENTS_MISMATCH) {
    runner.Fail("length_builder_resource_count_defense",
                "PlanBuilder accepted a corrupted computed-length resource count");
  } else {
    runner.Pass("length_builder_resource_count_defense");
  }
}
#endif

#if defined(PAE_ENABLE_SCHEMA_V08_VARIABLE_COMPILER)
void RunPlanBuilderVariableDefenseCases(TestRunner& runner) {
  const auto reject = [&runner](std::string_view case_id,
                                pae::test_support::VariableDraftMutation mutation) {
    const auto result =
        PlanBuilder::Freeze(pae::test_support::MakeCorruptedVariableDraft(mutation));
    if (result.Succeeded() || result.Diagnostic() == nullptr ||
        result.Diagnostic()->code != PlanBuildError::INVALID_MESSAGE_PLAN ||
        result.Diagnostic()->message_index != 0U) {
      runner.Fail(case_id, "PlanBuilder accepted a corrupted bounded payload descriptor");
      return;
    }
    runner.Pass(case_id);
  };
  reject("variable_builder_payload_index_defense",
         pae::test_support::VariableDraftMutation::INVALID_PAYLOAD_INDEX);
  reject("variable_builder_payload_range_defense",
         pae::test_support::VariableDraftMutation::REVERSED_PAYLOAD_RANGE);
  reject("variable_builder_frame_rederivation_defense",
         pae::test_support::VariableDraftMutation::INCORRECT_MAX_FRAME);
  reject("variable_builder_integrity_anchor_defense",
         pae::test_support::VariableDraftMutation::INVALID_DYNAMIC_INTEGRITY);
  reject("variable_builder_required_length_defense",
         pae::test_support::VariableDraftMutation::MISSING_COMPUTED_LENGTH);
  const auto late_container = PlanBuilder::Freeze(pae::test_support::MakeCorruptedVariableDraft(
      pae::test_support::VariableDraftMutation::LATE_BIT_CONTAINER));
  if (late_container.Succeeded() || late_container.Diagnostic() == nullptr ||
      late_container.Diagnostic()->code != PlanBuildError::INVALID_FIELD_PLAN ||
      late_container.Diagnostic()->message_index != 0U) {
    runner.Fail("variable_builder_bit_container_header_defense",
                "PlanBuilder accepted a bit container outside the bounded header");
  } else {
    runner.Pass("variable_builder_bit_container_header_defense");
  }

  const auto header_gap = PlanBuilder::Freeze(pae::test_support::MakeCorruptedVariableDraft(
      pae::test_support::VariableDraftMutation::HEADER_GAP));
  if (header_gap.Succeeded() || header_gap.Diagnostic() == nullptr ||
      header_gap.Diagnostic()->code != PlanBuildError::FRAME_NOT_FULLY_DEFINED ||
      header_gap.Diagnostic()->message_index != 0U) {
    runner.Fail("variable_builder_header_coverage_defense",
                "PlanBuilder accepted an undefined bounded header byte");
  } else {
    runner.Pass("variable_builder_header_coverage_defense");
  }
  reject("variable_builder_region_length_scope_defense",
         pae::test_support::VariableDraftMutation::REGION_COMPUTED_LENGTH);
  reject("variable_builder_sum8_trailer_width_defense",
         pae::test_support::VariableDraftMutation::TRAILER_LENGTH_MISMATCH);
  reject("variable_builder_no_integrity_trailer_width_defense",
         pae::test_support::VariableDraftMutation::TRAILER_WITHOUT_INTEGRITY);
  reject("variable_builder_crc16_trailer_width_defense",
         pae::test_support::VariableDraftMutation::CRC16_TRAILER_MISMATCH);
}
#endif

#if defined(PAE_ENABLE_SCHEMA_V09_STREAM_FRAMING)
SchemaIr MakeStreamBuilderDefenseSchema(FramingStrategy strategy) {
  SchemaIr schema = MakeCapabilityContractSchema();
  schema.schema_version = "0.9";
  auto& framing = schema.framing_profiles[0];
  framing.input_kind = InputKind::STREAM_CHUNK;
  framing.strategy = strategy;
  framing.frame_length_bytes = 2U;
  if (strategy == FramingStrategy::SYNC_FIXED_LENGTH) {
    framing.sync_bytes.push_back(0xA5U);
  }
  return schema;
}

void RunPlanBuilderStreamDefenseCases(TestRunner& runner) {
  const auto reject = [&runner](std::string_view case_id,
                                pae::test_support::StreamDraftMutation mutation,
                                PlanBuildError expected) {
    const auto result = PlanBuilder::Freeze(pae::test_support::MakeCorruptedStreamDraft(mutation));
    if (result.Succeeded() || result.Diagnostic() == nullptr ||
        result.Diagnostic()->code != expected) {
      runner.Fail(case_id, "PlanBuilder accepted a corrupted stream framing descriptor");
      return;
    }
    runner.Pass(case_id);
  };
  reject("stream_builder_strategy_union_defense",
         pae::test_support::StreamDraftMutation::INVALID_STRATEGY_UNION,
         PlanBuildError::INVALID_FRAMING_PLAN);
  reject("stream_builder_prefix_table_defense",
         pae::test_support::StreamDraftMutation::CORRUPTED_PREFIX_TABLE,
         PlanBuildError::INVALID_FRAMING_PLAN);
  reject("stream_builder_message_length_binding_defense",
         pae::test_support::StreamDraftMutation::MESSAGE_LENGTH_MISMATCH,
         PlanBuildError::INVALID_PIPELINE_PLAN);

  const auto expect_success = [&runner](std::string_view case_id, SchemaIr schema,
                                        std::string_view expected_version,
                                        InputKind expected_input_kind) {
    CompileDiagnostic diagnostic;
    auto draft = AssembleSchemaDraft(std::move(schema), std::nullopt, diagnostic);
    if (!draft) {
      runner.Fail(case_id, "failed to assemble a valid budgeted control Draft");
      return;
    }
    const auto result = PlanBuilder::Freeze(std::move(*draft));
    if (!result.Succeeded() || result.Plan() == nullptr ||
        result.Plan()->SchemaVersion() != expected_version ||
        result.Plan()->FramingProfiles()[0].input_kind != expected_input_kind) {
      runner.Fail(case_id, "PlanBuilder rejected a valid framing-version control Draft");
      return;
    }
    runner.Pass(case_id);
  };
  expect_success("stream_builder_v09_fixed_control",
                 MakeStreamBuilderDefenseSchema(FramingStrategy::FIXED_LENGTH), "0.9",
                 InputKind::STREAM_CHUNK);
  expect_success("stream_builder_v09_sync_fixed_control",
                 MakeStreamBuilderDefenseSchema(FramingStrategy::SYNC_FIXED_LENGTH), "0.9",
                 InputKind::STREAM_CHUNK);
  SchemaIr old_complete_control = MakeCapabilityContractSchema();
  old_complete_control.schema_version = "0.8";
  expect_success("stream_builder_v08_complete_record_control", std::move(old_complete_control),
                 "0.8", InputKind::COMPLETE_RECORD);

  const auto expect_budgeted_rejection = [&runner](std::string_view case_id, SchemaIr schema,
                                                   auto mutate) {
    CompileDiagnostic diagnostic;
    auto draft = AssembleSchemaDraft(std::move(schema), std::nullopt, diagnostic);
    if (!draft) {
      runner.Fail(case_id, "failed to assemble the valid budgeted Draft before mutation");
      return;
    }
    const auto result = PlanBuilder::Freeze(mutate(std::move(*draft)));
    if (result.Succeeded() || result.Diagnostic() == nullptr ||
        result.Diagnostic()->code != PlanBuildError::INVALID_FRAMING_PLAN ||
        result.Diagnostic()->framing_index != 0U) {
      runner.Fail(case_id, "PlanBuilder accepted a framing version or union residue");
      return;
    }
    runner.Pass(case_id);
  };
  expect_budgeted_rejection(
      "stream_builder_v08_stream_version_defense",
      MakeStreamBuilderDefenseSchema(FramingStrategy::FIXED_LENGTH), [](BudgetedPlanDraft draft) {
        return pae::test_support::SetDraftSchemaVersion(std::move(draft), "0.8");
      });
  expect_budgeted_rejection(
      "stream_builder_fixed_length_offset_residue_defense",
      MakeStreamBuilderDefenseSchema(FramingStrategy::FIXED_LENGTH), [](BudgetedPlanDraft draft) {
        return pae::test_support::SetFramingLengthOffset(std::move(draft), 1U);
      });
  expect_budgeted_rejection(
      "stream_builder_fixed_length_order_residue_defense",
      MakeStreamBuilderDefenseSchema(FramingStrategy::FIXED_LENGTH), [](BudgetedPlanDraft draft) {
        return pae::test_support::SetFramingLengthByteOrder(std::move(draft), ByteOrder::BIG);
      });
  expect_budgeted_rejection("stream_builder_sync_fixed_offset_residue_defense",
                            MakeStreamBuilderDefenseSchema(FramingStrategy::SYNC_FIXED_LENGTH),
                            [](BudgetedPlanDraft draft) {
                              return pae::test_support::SetFramingLengthOffset(std::move(draft),
                                                                               1U);
                            });
  expect_budgeted_rejection("stream_builder_sync_fixed_order_residue_defense",
                            MakeStreamBuilderDefenseSchema(FramingStrategy::SYNC_FIXED_LENGTH),
                            [](BudgetedPlanDraft draft) {
                              return pae::test_support::SetFramingLengthByteOrder(std::move(draft),
                                                                                  ByteOrder::BIG);
                            });
  SchemaIr complete_offset = MakeCapabilityContractSchema();
  complete_offset.schema_version = "0.8";
  expect_budgeted_rejection("stream_builder_complete_record_offset_residue_defense",
                            std::move(complete_offset), [](BudgetedPlanDraft draft) {
                              return pae::test_support::SetFramingLengthOffset(std::move(draft),
                                                                               1U);
                            });
  SchemaIr complete_order = MakeCapabilityContractSchema();
  complete_order.schema_version = "0.8";
  expect_budgeted_rejection("stream_builder_complete_record_order_residue_defense",
                            std::move(complete_order), [](BudgetedPlanDraft draft) {
                              return pae::test_support::SetFramingLengthByteOrder(std::move(draft),
                                                                                  ByteOrder::BIG);
                            });
}
#endif

#if defined(PAE_ENABLE_SCHEMA_V05_COMPILER)
bool ReadBinaryFile(const std::filesystem::path& path, std::string& output, std::string& error);
bool ReplaceOnce(std::string& value, std::string_view needle, std::string_view replacement);

enum class DecimalDraftShape { SINGLE_CONVERSION, TWO_CONVERSIONS, BITFIELD_MEMBER };

std::unique_ptr<BudgetedPlanDraft> AssembleDecimalDraft(DecimalDraftShape shape) {
  SchemaIr schema = MakeCapabilityContractSchema();
  schema.schema_version = "0.5";
  LinearConversionIr conversion;
  conversion.scale.numerator = 1;
  conversion.scale.denominator = 2U;
  conversion.scale.origin.json_pointer = "/messages/0/fields/1/conversion/scale";
  conversion.bias.numerator = 0;
  conversion.bias.denominator = 1U;
  conversion.bias.origin.json_pointer = "/messages/0/fields/1/conversion/bias";
  conversion.origin.json_pointer = "/messages/0/fields/1/conversion";
  schema.messages[0].fields[1].conversion = conversion;

  if (shape != DecimalDraftShape::SINGLE_CONVERSION) {
    schema.messages[0].frame_length_bytes = 3U;
    schema.messages[0].matcher_clauses[0].length_bytes = 3U;
  }
  if (shape == DecimalDraftShape::TWO_CONVERSIONS) {
    FieldIr second = schema.messages[0].fields[1];
    second.id = "second_value";
    second.display_name = "Second value";
    second.source_ref = "SYNTHETIC_FROM_SCRATCH:capability_contract#second_value";
    second.wire.byte_offset = 2U;
    second.wire.origin.json_pointer = "/messages/0/fields/2/wire";
    second.encode.origin.json_pointer = "/messages/0/fields/2/encode";
    second.conversion->scale.origin.json_pointer = "/messages/0/fields/2/conversion/scale";
    second.conversion->bias.origin.json_pointer = "/messages/0/fields/2/conversion/bias";
    second.conversion->origin.json_pointer = "/messages/0/fields/2/conversion";
    second.origin.json_pointer = "/messages/0/fields/2";
    schema.messages[0].fields.push_back(std::move(second));
  } else if (shape == DecimalDraftShape::BITFIELD_MEMBER) {
    BitContainerIr container;
    container.id = "flags";
    container.byte_offset = 2U;
    container.byte_width = 1U;
    container.bit_numbering = BitNumbering::LSB0;
    container.origin.json_pointer = "/messages/0/bit_containers/0";
    schema.messages[0].bit_containers.push_back(std::move(container));

    FieldIr member;
    member.id = "enabled";
    member.display_name = "Enabled";
    member.source_ref = "SYNTHETIC_FROM_SCRATCH:capability_contract#enabled";
    member.value_type = ValueType::BOOL;
    member.wire.codec = WireCodec::BITFIELD;
    member.wire.container_id = "flags";
    member.wire.bit_width = 1U;
    member.wire.origin.json_pointer = "/messages/0/fields/2/wire";
    member.encode.origin.json_pointer = "/messages/0/fields/2/encode";
    member.origin.json_pointer = "/messages/0/fields/2";
    schema.messages[0].fields.push_back(std::move(member));
  }

  auto validated = DomainValidator::Validate(std::move(schema));
  if (!validated.Succeeded()) return nullptr;
  auto budgeted = ResourceBudgetValidator::Validate(std::move(validated).TakeCapability());
  if (!budgeted.Succeeded()) return nullptr;
  auto assembled = PlanDraftAssembler::Assemble(std::move(budgeted).TakeCapability());
  if (!assembled.Succeeded()) return nullptr;
  return std::make_unique<BudgetedPlanDraft>(std::move(assembled).TakeCapability());
}

void RunDecimalCompilerCases(TestRunner& runner, const std::filesystem::path& sample_path,
                             const std::filesystem::path& inherited_path) {
  std::string sample;
  std::string error;
  if (!ReadBinaryFile(sample_path, sample, error)) {
    runner.Fail("decimal_v05_valid_mixed", error);
    return;
  }
  CompileResult valid = CompileJsonToPlan(sample);
  if (!valid.Succeeded() || valid.Plan() == nullptr || valid.Plan()->SchemaVersion() != "0.5" ||
      valid.Plan()->Conversions().size() != 2U ||
      valid.Plan()->GetResourceRequirements().total_conversion_count != 2U) {
    runner.Fail("decimal_v05_valid_mixed",
                "valid Schema 0.5 sample did not freeze two conversions");
    return;
  }
  const auto& first = valid.Plan()->Conversions()[0];
  const auto& second = valid.Plan()->Conversions()[1];
  const bool coefficients_ok =
      first.decimal_places == 1U && first.scale_coefficient.words[0] == 4294967291U &&
      first.scale_coefficient.words[1] == 2147483647U && first.scale_coefficient.words[2] == 2U &&
      !first.scale_coefficient.negative && first.bias_coefficient.words[0] == 0U &&
      first.bias_coefficient.words[1] == 2147483648U && first.bias_coefficient.words[2] == 2U &&
      first.bias_coefficient.negative && second.scale_numerator == 1 &&
      second.scale_denominator == 2U && second.bias_numerator == 0 &&
      second.bias_denominator == 1U && second.scale_coefficient.words[0] == 5U;
  if (!coefficients_ok) {
    runner.Fail("decimal_v05_valid_mixed",
                "frozen reduced rationals or wide A/B coefficients differ");
    return;
  }
  const PlanMemoryReport& report = valid.Plan()->GetPlanMemoryReport();
  if (!MemoryReportIsAccounted(report) ||
      report.extension_bytes != sizeof(pae::protocol_plan::LinearConversionDescriptor) * 2U) {
    runner.Fail("decimal_v05_resource_accounting", "conversion table is not exactly accounted");
  } else {
    runner.Pass("decimal_v05_resource_accounting");
  }
  CompileResult exact = pae::config_compiler::CompileJsonToPlanWithPlanMemoryLimitForTest(
      sample, report.accounted_total_bytes);
  CompileResult below = pae::config_compiler::CompileJsonToPlanWithPlanMemoryLimitForTest(
      sample, report.accounted_total_bytes - 1U);
  const CompileDiagnostic* below_diagnostic = below.Diagnostic();
  if (!exact.Succeeded() || below.Succeeded() || below_diagnostic == nullptr ||
      below_diagnostic->stage != CompileStage::RESOURCE_BUDGET ||
      below_diagnostic->code != CompileError::RESOURCE_LIMIT_EXCEEDED ||
      below_diagnostic->required_bytes != report.accounted_total_bytes ||
      below_diagnostic->limit_bytes != report.accounted_total_bytes - 1U) {
    runner.Fail("decimal_v05_budget_boundary", "exact and limit-minus-one admission diverged");
  } else {
    runner.Pass("decimal_v05_budget_boundary");
  }
  auto allocation_source = AssembleDecimalDraft(DecimalDraftShape::SINGLE_CONVERSION);
  bool allocation_cleanup_ok = allocation_source != nullptr;
  std::size_t allocation_count = 0U;
  if (allocation_source != nullptr) {
    PlanBuildResult frozen = PlanBuilder::Freeze(std::move(*allocation_source));
    allocation_cleanup_ok = frozen.Succeeded();
    if (frozen.Succeeded())
      allocation_count = frozen.Plan()->GetPlanMemoryReport().allocation_count;
  }
  for (std::size_t ordinal = 1U; allocation_cleanup_ok && ordinal <= allocation_count + 1U;
       ++ordinal) {
    auto draft = AssembleDecimalDraft(DecimalDraftShape::SINGLE_CONVERSION);
    pae::protocol_plan::test_only::PlanMemoryTestProbe probe;
    if (draft == nullptr) {
      allocation_cleanup_ok = false;
      break;
    }
    PlanBuildResult injected = PlanBuilder::Freeze(
        pae::test_support::ConfigurePlanMemoryFailure(std::move(*draft), ordinal, &probe));
    allocation_cleanup_ok = !injected.Succeeded() && injected.Diagnostic() != nullptr &&
                            injected.Diagnostic()->code == PlanBuildError::ALLOCATION_FAILED &&
                            probe.LiveUpstreamBytes() == 0U &&
                            probe.LiveUpstreamAllocations() == 0U;
  }
  if (allocation_cleanup_ok) {
    runner.Pass("decimal_v05_allocation_cleanup");
  } else {
    runner.Fail("decimal_v05_allocation_cleanup", "conversion freeze fault injection leaked");
  }
  const std::string snapshot = MakeDeterministicPlanSnapshot(*valid.Plan());
  if (snapshot.find("pae_plan_bundle_v0.5_decimal_compiler_slice") == std::string::npos ||
      snapshot.find("\"conversion_index\":0") == std::string::npos ||
      snapshot.find("\"total_conversion_count\":2") == std::string::npos) {
    runner.Fail("decimal_v05_snapshot", "snapshot omitted v0.5 conversion identity or index");
  } else {
    runner.Pass("decimal_v05_snapshot");
  }
  runner.Pass("decimal_v05_valid_mixed");

  const auto expect_failure = [&runner, &sample](std::string_view case_id, std::string_view from,
                                                 std::string_view to, CompileStage stage,
                                                 CompileError code, std::string_view pointer) {
    std::string input = sample;
    if (!ReplaceOnce(input, from, to)) {
      runner.Fail(case_id, "mutation token was not found");
      return;
    }
    CompileResult result = CompileJsonToPlan(input);
    const CompileDiagnostic* diagnostic = result.Diagnostic();
    if (result.Succeeded() || diagnostic == nullptr || diagnostic->stage != stage ||
        diagnostic->code != code || diagnostic->json_pointer != pointer) {
      std::ostringstream detail;
      detail << "expected " << ToString(stage) << '/' << ToString(code) << " at " << pointer;
      if (diagnostic == nullptr) {
        detail << ", got no diagnostic";
      } else {
        detail << ", got " << ToString(diagnostic->stage) << '/' << ToString(diagnostic->code)
               << " at " << diagnostic->json_pointer;
      }
      runner.Fail(case_id, detail.str());
      return;
    }
    runner.Pass(case_id);
  };
  expect_failure("decimal_v05_old_schema_rejects_conversion", "\"schema_version\": \"0.5\"",
                 "\"schema_version\": \"0.4\"", CompileStage::STRUCTURAL,
                 CompileError::UNKNOWN_PROPERTY, "/messages/0/fields/0/conversion");
  expect_failure("decimal_v05_fraction_token", "9223372036854775807", "1.5",
                 CompileStage::STRUCTURAL, CompileError::INTEGER_NOT_EXACT,
                 "/messages/0/fields/0/conversion/scale/numerator");
  expect_failure("decimal_v05_author_denominator_limit", "\"denominator\": 6",
                 "\"denominator\": 1000000000000000001", CompileStage::STRUCTURAL,
                 CompileError::INTEGER_OUT_OF_RANGE,
                 "/messages/0/fields/1/conversion/scale/denominator");
  expect_failure("decimal_v05_bias_author_denominator_limit",
                 "\"bias\": {\"numerator\": 0, \"denominator\": 1000}",
                 "\"bias\": {\"numerator\": 1, \"denominator\": 1000000000000000001}",
                 CompileStage::STRUCTURAL, CompileError::INTEGER_OUT_OF_RANGE,
                 "/messages/0/fields/1/conversion/bias/denominator");
  expect_failure("decimal_v05_scale_non_terminating", "\"denominator\": 6", "\"denominator\": 7",
                 CompileStage::DOMAIN_VALIDATION, CompileError::VALUE_NOT_REPRESENTABLE,
                 "/messages/0/fields/1/conversion/scale/denominator");
  expect_failure(
      "decimal_v05_bias_non_terminating", "\"bias\": {\"numerator\": 0, \"denominator\": 1000}",
      "\"bias\": {\"numerator\": 1, \"denominator\": 7}", CompileStage::DOMAIN_VALIDATION,
      CompileError::VALUE_NOT_REPRESENTABLE, "/messages/0/fields/1/conversion/bias/denominator");
  expect_failure("decimal_v05_scale_decimal_places", "\"denominator\": 6",
                 "\"denominator\": 576460752303423488", CompileStage::DOMAIN_VALIDATION,
                 CompileError::VALUE_NOT_REPRESENTABLE,
                 "/messages/0/fields/1/conversion/scale/denominator");
  expect_failure("decimal_v05_bias_decimal_places",
                 "\"bias\": {\"numerator\": 0, \"denominator\": 1000}",
                 "\"bias\": {\"numerator\": 1, \"denominator\": 576460752303423488}",
                 CompileStage::DOMAIN_VALIDATION, CompileError::VALUE_NOT_REPRESENTABLE,
                 "/messages/0/fields/1/conversion/bias/denominator");
  std::string both_non_terminating = sample;
  const bool both_mutated =
      ReplaceOnce(both_non_terminating, "\"denominator\": 6", "\"denominator\": 7") &&
      ReplaceOnce(both_non_terminating, "\"bias\": {\"numerator\": 0, \"denominator\": 1000}",
                  "\"bias\": {\"numerator\": 1, \"denominator\": 7}");
  CompileResult both_result = both_mutated ? CompileJsonToPlan(both_non_terminating)
                                           : CompileResult::Failure(CompileDiagnostic{});
  const CompileDiagnostic* both_diagnostic = both_result.Diagnostic();
  if (!both_mutated || both_result.Succeeded() || both_diagnostic == nullptr ||
      both_diagnostic->stage != CompileStage::DOMAIN_VALIDATION ||
      both_diagnostic->code != CompileError::VALUE_NOT_REPRESENTABLE ||
      both_diagnostic->json_pointer != "/messages/0/fields/1/conversion/scale/denominator") {
    runner.Fail("decimal_v05_scale_precedes_bias", "scale did not retain diagnostic priority");
  } else {
    runner.Pass("decimal_v05_scale_precedes_bias");
  }
  expect_failure("decimal_v05_zero_scale", "\"numerator\": 3, \"denominator\": 6",
                 "\"numerator\": 0, \"denominator\": 6", CompileStage::DOMAIN_VALIDATION,
                 CompileError::VALUE_NOT_REPRESENTABLE,
                 "/messages/0/fields/1/conversion/scale/numerator");
  expect_failure("decimal_v05_unknown_conversion_property", "\"kind\": \"linear\"",
                 "\"kind\": \"linear\", \"unexpected\": 1", CompileStage::STRUCTURAL,
                 CompileError::UNKNOWN_PROPERTY, "/messages/0/fields/0/conversion/unexpected");
  expect_failure("decimal_v05_constant_conversion", "\"encode\": {\"source\": \"input\"}",
                 "\"encode\": {\"source\": \"constant\", \"value\": 1}",
                 CompileStage::DOMAIN_VALIDATION, CompileError::UNSUPPORTED_FEATURE,
                 "/messages/0/fields/0/encode/source");
  expect_failure("decimal_v05_bitfield_conversion", "\"value_type\": \"BOOL\"",
                 "\"value_type\": \"BOOL\", \"conversion\": {\"kind\": \"linear\", "
                 "\"output_type\": \"DECIMAL64\", \"scale\": {\"numerator\": 1, "
                 "\"denominator\": 1}, \"bias\": {\"numerator\": 0, \"denominator\": 1}}",
                 CompileStage::STRUCTURAL, CompileError::UNKNOWN_PROPERTY,
                 "/messages/0/fields/3/conversion");

  std::string maximum_denominator = sample;
  if (!ReplaceOnce(maximum_denominator, "\"denominator\": 6",
                   "\"denominator\": 1000000000000000000") ||
      !CompileJsonToPlan(maximum_denominator).Succeeded()) {
    runner.Fail("decimal_v05_maximum_denominator", "valid author maximum was rejected");
  } else {
    runner.Pass("decimal_v05_maximum_denominator");
  }

  std::string inherited;
  if (!ReadBinaryFile(inherited_path, inherited, error) ||
      !ReplaceOnce(inherited, "\"schema_version\": \"0.1\"", "\"schema_version\": \"0.5\"")) {
    runner.Fail("decimal_v05_inherited_no_conversion", "could not prepare inherited v0.5 input");
  } else {
    CompileResult inherited_result = CompileJsonToPlan(inherited);
    if (!inherited_result.Succeeded() || inherited_result.Plan() == nullptr ||
        !inherited_result.Plan()->Conversions().empty()) {
      runner.Fail("decimal_v05_inherited_no_conversion", "v0.5 inherited-only plan failed");
    } else {
      runner.Pass("decimal_v05_inherited_no_conversion");
    }
    const std::string conversion_text =
        ", \"conversion\": {\"kind\": \"linear\", \"output_type\": \"DECIMAL64\", "
        "\"scale\": {\"numerator\": 1, \"denominator\": 10}, "
        "\"bias\": {\"numerator\": 0, \"denominator\": 1}}";
    for (const std::string_view version : {"0.1", "0.2", "0.3", "0.4"}) {
      std::string old = inherited;
      ReplaceOnce(old, "\"schema_version\": \"0.5\"",
                  std::string{"\"schema_version\": \""} + std::string{version} + "\"");
      ReplaceOnce(old, "\"encode\": {\"source\": \"input\"}",
                  std::string{"\"encode\": {\"source\": \"input\"}"} + conversion_text);
      CompileResult old_result = CompileJsonToPlan(old);
      const CompileDiagnostic* old_diagnostic = old_result.Diagnostic();
      const std::string case_id = "decimal_old_schema_rejects_conversion_" + std::string{version};
      if (old_result.Succeeded() || old_diagnostic == nullptr ||
          old_diagnostic->stage != CompileStage::STRUCTURAL ||
          old_diagnostic->code != CompileError::UNKNOWN_PROPERTY ||
          old_diagnostic->json_pointer != "/messages/0/fields/0/conversion") {
        runner.Fail(case_id, "old schema did not reject conversion at the field property");
      } else {
        runner.Pass(case_id);
      }
    }
  }

  const auto reject_corrupt = [&runner](std::string_view case_id, DecimalDraftShape shape,
                                        pae::test_support::ConversionDraftMutation mutation,
                                        PlanBuildError expected_code,
                                        std::size_t expected_message_index,
                                        std::size_t expected_field_index) {
    auto control = AssembleDecimalDraft(shape);
    auto source = AssembleDecimalDraft(shape);
    if (control == nullptr || source == nullptr ||
        !PlanBuilder::Freeze(std::move(*control)).Succeeded()) {
      runner.Fail(case_id, "legal budgeted conversion control did not freeze");
      return;
    }
    PlanBuildResult result =
        PlanBuilder::Freeze(pae::test_support::MutateConversionDraft(std::move(*source), mutation));
    const PlanBuildDiagnostic* diagnostic = result.Diagnostic();
    if (result.Succeeded() || diagnostic == nullptr || diagnostic->code != expected_code ||
        diagnostic->message_index != expected_message_index ||
        diagnostic->field_index != expected_field_index) {
      runner.Fail(case_id, "unexpected PlanBuilder rejection code or location");
      return;
    }
    runner.Pass(case_id);
  };
  constexpr std::size_t invalid = pae::protocol_plan::kInvalidPlanBuildIndex;
  using Mutation = pae::test_support::ConversionDraftMutation;
  reject_corrupt("decimal_v05_builder_coefficient_defense", DecimalDraftShape::SINGLE_CONVERSION,
                 Mutation::CORRUPTED_COEFFICIENT, PlanBuildError::INVALID_FIELD_PLAN, invalid,
                 invalid);
  reject_corrupt("decimal_v05_builder_index_defense", DecimalDraftShape::SINGLE_CONVERSION,
                 Mutation::INVALID_INDEX, PlanBuildError::INVALID_FIELD_PLAN, 0U, 1U);
  reject_corrupt("decimal_v05_builder_raw_type_defense", DecimalDraftShape::SINGLE_CONVERSION,
                 Mutation::RAW_TYPE_MISMATCH, PlanBuildError::INVALID_FIELD_PLAN, 0U, 1U);
  reject_corrupt("decimal_v05_builder_unreferenced_defense", DecimalDraftShape::SINGLE_CONVERSION,
                 Mutation::UNREFERENCED_DESCRIPTOR, PlanBuildError::INVALID_FIELD_PLAN, invalid,
                 invalid);
  reject_corrupt("decimal_v05_builder_duplicate_reference_defense",
                 DecimalDraftShape::TWO_CONVERSIONS, Mutation::DUPLICATE_REFERENCE,
                 PlanBuildError::INVALID_FIELD_PLAN, invalid, invalid);
  reject_corrupt("decimal_v05_builder_old_schema_residue_defense",
                 DecimalDraftShape::SINGLE_CONVERSION, Mutation::OLD_SCHEMA_RESIDUE,
                 PlanBuildError::INVALID_FIELD_PLAN, invalid, invalid);
  reject_corrupt("decimal_v05_builder_bitfield_reference_defense",
                 DecimalDraftShape::BITFIELD_MEMBER, Mutation::BITFIELD_REFERENCE,
                 PlanBuildError::INVALID_FIELD_PLAN, 0U, 2U);
  reject_corrupt("decimal_v05_builder_constant_reference_defense",
                 DecimalDraftShape::SINGLE_CONVERSION, Mutation::CONSTANT_REFERENCE,
                 PlanBuildError::INVALID_FIELD_PLAN, 0U, 1U);
  reject_corrupt("decimal_v05_builder_resource_count_defense", DecimalDraftShape::SINGLE_CONVERSION,
                 Mutation::RESOURCE_COUNT_MISMATCH, PlanBuildError::RESOURCE_REQUIREMENTS_MISMATCH,
                 invalid, invalid);
}
#endif

void RunPlanBuilderInt64DefenseCase(TestRunner& runner) {
  const auto make_draft = [&runner](ValueType type) -> std::unique_ptr<BudgetedPlanDraft> {
    auto schema = MakeCapabilityContractSchema();
    schema.schema_version = "0.4";
    auto& field = schema.messages[0].fields[1];
    field.value_type = type;
    if (type != ValueType::INT64) {
      pae::config_compiler::BitContainerIr container;
      container.id = "flags";
      container.byte_offset = 1U;
      container.byte_width = 1U;
      schema.messages[0].bit_containers.push_back(container);
      field.wire = WireIr{};
      field.wire.codec = WireCodec::BITFIELD;
      field.wire.container_id = "flags";
      field.wire.bit_width = 1U;
      if (type == ValueType::ENUM) {
        pae::config_compiler::EnumEntryIr entry;
        entry.id = "zero";
        entry.display_name = "Zero";
        field.enum_entries.push_back(entry);
      }
    }
    auto validated = DomainValidator::Validate(std::move(schema));
    if (!validated.Succeeded()) {
      runner.Fail("int64_defense_fixture", "valid fixture failed domain validation");
      return nullptr;
    }
    auto budgeted = ResourceBudgetValidator::Validate(std::move(validated).TakeCapability());
    if (!budgeted.Succeeded()) {
      runner.Fail("int64_defense_fixture", "valid fixture failed budget validation");
      return nullptr;
    }
    auto assembled = PlanDraftAssembler::Assemble(std::move(budgeted).TakeCapability());
    if (!assembled.Succeeded()) {
      runner.Fail("int64_defense_fixture", "valid fixture failed assembly");
      return nullptr;
    }
    return std::make_unique<BudgetedPlanDraft>(std::move(assembled).TakeCapability());
  };
  const auto reject = [&runner](const std::string& id, BudgetedPlanDraft draft) {
    const auto rejected = PlanBuilder::Freeze(std::move(draft));
    if (rejected.Succeeded() || rejected.Diagnostic() == nullptr ||
        rejected.Diagnostic()->code != PlanBuildError::INVALID_FIELD_PLAN ||
        rejected.Diagnostic()->message_index != 0U || rejected.Diagnostic()->field_index != 1U) {
      runner.Fail(id, rejected.Succeeded() ? "Freeze published the corrupted legal-budget Draft"
                                           : "Draft rejected at the wrong diagnostic");
    } else {
      runner.Pass(id);
    }
  };
  for (const auto type : {ValueType::INT64, ValueType::UINT64, ValueType::BOOL, ValueType::ENUM}) {
    auto control = make_draft(type);
    if (!control) continue;
    if (!PlanBuilder::Freeze(std::move(*control)).Succeeded()) {
      runner.Fail("int64_defense_control", "uncorrupted budgeted Draft must publish");
      continue;
    }
    runner.Pass("int64_defense_control");
    if (type == ValueType::INT64) {
      for (const char* version : {"0.1", "0.2", "0.3"}) {
        auto draft = make_draft(type);
        if (draft)
          reject(std::string("int64_builder_schema_") + version,
                 pae::test_support::SetDraftSchemaVersion(std::move(*draft), version));
      }
    } else {
      auto draft = make_draft(type);
      if (draft)
        reject("bit_input_signed_constant_" + std::to_string(static_cast<int>(type)),
               pae::test_support::InjectSignedConstant(std::move(*draft)));
    }
  }
  const auto result =
      PlanBuilder::Freeze(pae::test_support::MakeInt64DraftWithOutOfRangeConstant());
  if (result.Succeeded() || result.Diagnostic() == nullptr ||
      result.Diagnostic()->code != PlanBuildError::INVALID_FIELD_PLAN ||
      result.Diagnostic()->message_index != 0U || result.Diagnostic()->field_index != 0U) {
    runner.Fail("int64_builder_wire_range_defense",
                "PlanBuilder accepted an out-of-range signed constant in a corrupted Draft");
  } else {
    runner.Pass("int64_builder_wire_range_defense");
  }
}

#if defined(PAE_ENABLE_SCHEMA_V10_ASCII_TEXT_CODEC)
void RunPlanBuilderAsciiTextDefenseCases(TestRunner& runner) {
  const auto make_draft = [&runner]() -> std::unique_ptr<BudgetedPlanDraft> {
    CompileDiagnostic diagnostic;
    auto draft = AssembleSchemaDraft(MakeAsciiTextContractSchema(), std::nullopt, diagnostic);
    if (draft == nullptr) {
      runner.Fail("ascii_text_builder_fixture", "valid ASCII fixture failed before PlanBuilder");
    }
    return draft;
  };
  auto control = make_draft();
  if (control == nullptr || !PlanBuilder::Freeze(std::move(*control)).Succeeded()) {
    runner.Fail("ascii_text_builder_control", "valid budgeted ASCII Draft did not freeze");
  } else {
    runner.Pass("ascii_text_builder_control");
  }
  const auto reject = [&runner, &make_draft](std::string_view case_id,
                                             pae::test_support::AsciiTextDraftMutation mutation,
                                             PlanBuildError expected) {
    auto draft = make_draft();
    if (draft == nullptr) return;
    const PlanBuildResult result =
        PlanBuilder::Freeze(pae::test_support::MutateAsciiTextDraft(std::move(*draft), mutation));
    if (result.Succeeded() || result.Diagnostic() == nullptr ||
        result.Diagnostic()->code != expected) {
      runner.Fail(case_id, "corrupted ASCII Draft was accepted or rejected at the wrong gate");
    } else {
      runner.Pass(case_id);
    }
  };
  using Mutation = pae::test_support::AsciiTextDraftMutation;
  reject("ascii_text_builder_prefix_table_defense", Mutation::CORRUPTED_PREFIX_TABLE,
         PlanBuildError::INVALID_MESSAGE_PLAN);
  reject("ascii_text_builder_resource_count_defense", Mutation::RESOURCE_COUNT_MISMATCH,
         PlanBuildError::RESOURCE_REQUIREMENTS_MISMATCH);
  reject("ascii_text_builder_old_schema_residue_defense", Mutation::OLD_SCHEMA_RESIDUE,
         PlanBuildError::INVALID_MESSAGE_PLAN);
  reject("ascii_text_builder_field_type_defense", Mutation::FIELD_TYPE_MISMATCH,
         PlanBuildError::INVALID_FIELD_PLAN);
}
#if defined(PAE_ENABLE_SCHEMA_V11_ASCII_STREAM_FRAMING)
void RunPlanBuilderAsciiStreamDefenseCases(TestRunner& runner) {
  const auto make_draft = [&runner]() -> std::unique_ptr<BudgetedPlanDraft> {
    CompileDiagnostic diagnostic;
    auto draft = AssembleSchemaDraft(MakeAsciiStreamContractSchema(), std::nullopt, diagnostic);
    if (draft == nullptr) {
      runner.Fail("ascii_stream_builder_fixture", "valid stream fixture failed before PlanBuilder");
    }
    return draft;
  };
  auto control = make_draft();
  if (control == nullptr || !PlanBuilder::Freeze(std::move(*control)).Succeeded()) {
    runner.Fail("ascii_stream_builder_control", "valid ASCII stream Draft did not freeze");
  } else {
    runner.Pass("ascii_stream_builder_control");
  }
  const auto reject = [&runner, &make_draft](std::string_view case_id,
                                             pae::test_support::AsciiStreamDraftMutation mutation,
                                             PlanBuildError expected) {
    auto draft = make_draft();
    if (draft == nullptr) return;
    const PlanBuildResult result =
        PlanBuilder::Freeze(pae::test_support::MutateAsciiStreamDraft(std::move(*draft), mutation));
    if (result.Succeeded() || result.Diagnostic() == nullptr ||
        result.Diagnostic()->code != expected) {
      runner.Fail(case_id, result.Succeeded()
                               ? "corrupted ASCII stream Draft passed the Builder defense"
                               : "Builder rejected at code " +
                                     std::to_string(static_cast<int>(result.Diagnostic()->code)));
    } else {
      runner.Pass(case_id);
    }
  };
  using Mutation = pae::test_support::AsciiStreamDraftMutation;
  reject("ascii_stream_builder_terminator_defense", Mutation::CORRUPTED_TERMINATOR,
         PlanBuildError::INVALID_FRAMING_PLAN);
  reject("ascii_stream_builder_profile_bound_defense", Mutation::PROFILE_TOO_SHORT,
         PlanBuildError::INVALID_PIPELINE_PLAN);
  reject("ascii_stream_builder_boundary_defense", Mutation::BOUNDARY_UNPROVEN,
         PlanBuildError::INVALID_PIPELINE_PLAN);
  reject("ascii_stream_builder_decode_candidate_defense", Mutation::NO_DECODE_CANDIDATE,
         PlanBuildError::INVALID_PIPELINE_PLAN);
}
#endif
#endif

bool ReadBinaryFile(const std::filesystem::path& path, std::string& output, std::string& error) {
  std::ifstream stream{path, std::ios::binary};
  if (!stream) {
    error = "cannot open test data file: " + path.generic_string();
    return false;
  }
  std::ostringstream buffer;
  buffer << stream.rdbuf();
  if (!stream.good() && !stream.eof()) {
    error = "cannot read test data file: " + path.generic_string();
    return false;
  }
  output = buffer.str();
  return true;
}

bool ReplaceOnce(std::string& value, std::string_view needle, std::string_view replacement) {
  const std::size_t offset = value.find(needle);
  if (offset == std::string::npos) {
    return false;
  }
  value.replace(offset, needle.size(), replacement);
  return true;
}

std::string RepeatUtf8(std::string_view token, std::size_t count) {
  std::string output;
  output.reserve(token.size() * count);
  for (std::size_t index = 0U; index < count; ++index) {
    output.append(token);
  }
  return output;
}

std::optional<std::size_t> FindJsonObjectEnd(std::string_view json, std::size_t object_begin) {
  if (object_begin >= json.size() || json[object_begin] != '{') {
    return std::nullopt;
  }
  std::size_t depth = 0U;
  bool in_string = false;
  bool escaped = false;
  for (std::size_t index = object_begin; index < json.size(); ++index) {
    const char character = json[index];
    if (in_string) {
      if (escaped) {
        escaped = false;
      } else if (character == '\\') {
        escaped = true;
      } else if (character == '"') {
        in_string = false;
      }
      continue;
    }
    if (character == '"') {
      in_string = true;
    } else if (character == '{') {
      ++depth;
    } else if (character == '}') {
      --depth;
      if (depth == 0U) {
        return index + 1U;
      }
    }
  }
  return std::nullopt;
}

bool MakeAmbiguousMatcherInput(std::string& json, std::string& error) {
  if (!ReplaceOnce(json, "\"message_ids\": [\"minimal_message\"]",
                   "\"message_ids\": [\"minimal_message\", \"minimal_message_b\"]")) {
    error = "pipeline message_ids mutation token was not found";
    return false;
  }
  const std::size_t messages_key = json.find("\"messages\": [");
  const std::size_t object_begin =
      messages_key == std::string::npos ? std::string::npos : json.find('{', messages_key);
  if (object_begin == std::string::npos) {
    error = "message object start was not found";
    return false;
  }
  const std::optional<std::size_t> object_end = FindJsonObjectEnd(json, object_begin);
  if (!object_end.has_value()) {
    error = "message object end was not found";
    return false;
  }
  std::string duplicate = json.substr(object_begin, *object_end - object_begin);
  if (!ReplaceOnce(duplicate, "\"id\": \"minimal_message\"", "\"id\": \"minimal_message_b\"")) {
    error = "duplicate message ID mutation token was not found";
    return false;
  }
  json.insert(*object_end, ",\n    " + duplicate);
  return true;
}

struct ExpectedFailure {
  CompileStage stage = CompileStage::INTERNAL;
  CompileError code = CompileError::INTERNAL_CONTRACT_VIOLATION;
  std::optional<std::string> json_pointer;
  std::optional<std::string> detail_substring;
};

void RunFailureCase(TestRunner& runner, std::string_view case_id, std::string_view input,
                    const ExpectedFailure& expected) {
  const CompileResult result = CompileJsonToPlan(input);
  if (result.Succeeded() || result.Plan() != nullptr || result.Diagnostic() == nullptr) {
    runner.Fail(case_id, "expected fail-closed diagnostic with no partial PlanBundle");
    return;
  }

  const CompileDiagnostic& actual = *result.Diagnostic();
  std::ostringstream mismatch;
  bool matched = true;
  if (actual.stage != expected.stage) {
    matched = false;
    mismatch << "expected_stage=" << ToString(expected.stage)
             << " actual_stage=" << ToString(actual.stage) << ' ';
  }
  if (actual.code != expected.code) {
    matched = false;
    mismatch << "expected_code=" << ToString(expected.code)
             << " actual_code=" << ToString(actual.code) << ' ';
  }
  if (expected.json_pointer.has_value() && actual.json_pointer != *expected.json_pointer) {
    matched = false;
    mismatch << "expected_pointer=" << *expected.json_pointer
             << " actual_pointer=" << actual.json_pointer << ' ';
  }
  if (expected.detail_substring.has_value() &&
      actual.detail.find(*expected.detail_substring) == std::string::npos) {
    matched = false;
    mismatch << "expected_detail_substring=" << *expected.detail_substring
             << " actual_detail=" << actual.detail << ' ';
  }

  if (!matched) {
    runner.Fail(case_id, mismatch.str());
    return;
  }
  runner.Pass(case_id);
}

bool ExpectSnapshotFragment(std::string_view snapshot, std::string_view fragment,
                            std::ostringstream& error) {
  if (snapshot.find(fragment) != std::string_view::npos) {
    return true;
  }
  error << "missing_snapshot_fragment=" << fragment << ' ';
  return false;
}

void RunSyntheticLabPlanCase(TestRunner& runner, const std::filesystem::path& input_path,
                             const std::filesystem::path& expected_snapshot_path) {
  constexpr std::string_view kCaseId = "valid_synthetic_lab_plan_snapshot";
  std::string input;
  std::string file_error;
  if (!ReadBinaryFile(input_path, input, file_error)) {
    runner.Fail(kCaseId, file_error);
    return;
  }

  CompileResult first = CompileJsonToPlan(input);
  CompileResult second = CompileJsonToPlan(input);
  if (!first.Succeeded() || !second.Succeeded()) {
    std::ostringstream error;
    error << "legal sample did not compile";
    if (first.Diagnostic() != nullptr) {
      error << " first_stage=" << ToString(first.Diagnostic()->stage)
            << " first_code=" << ToString(first.Diagnostic()->code)
            << " first_pointer=" << first.Diagnostic()->json_pointer;
    }
    if (second.Diagnostic() != nullptr) {
      error << " second_stage=" << ToString(second.Diagnostic()->stage)
            << " second_code=" << ToString(second.Diagnostic()->code)
            << " second_pointer=" << second.Diagnostic()->json_pointer;
    }
    runner.Fail(kCaseId, error.str());
    return;
  }

  const auto& first_plan = *first.Plan();
  const auto& requirements = first_plan.GetResourceRequirements();
  const std::string first_snapshot = MakeDeterministicPlanSnapshot(first_plan);
  const std::string second_snapshot = MakeDeterministicPlanSnapshot(*second.Plan());
  std::string expected_snapshot;
  if (!ReadBinaryFile(expected_snapshot_path, expected_snapshot, file_error)) {
    runner.Fail(kCaseId, file_error);
    return;
  }
  while (!expected_snapshot.empty() &&
         (expected_snapshot.back() == '\n' || expected_snapshot.back() == '\r')) {
    expected_snapshot.pop_back();
  }

  std::ostringstream error;
  bool valid = true;
  const auto Check = [&](bool condition, std::string_view label) {
    if (!condition) {
      valid = false;
      error << "failed_expectation=" << label << ' ';
    }
  };

  Check(first_plan.SchemaVersion() == "0.1", "schema_version");
  Check(first_plan.ProtocolId() == "synthetic_lab_exchange", "protocol_id");
  Check(first_plan.ProtocolVersion() == "0.1-synthetic", "protocol_version");
  Check(first_plan.FramingProfiles().size() == 1U, "framing_count");
  Check(first_plan.Pipelines().size() == 2U, "pipeline_count");
  Check(first_plan.Messages().size() == 2U, "message_count");
  Check(requirements.max_frame_bytes == 13U, "max_frame_bytes");
  Check(requirements.total_field_count == 10U, "total_field_count");
  Check(requirements.total_matcher_count == 4U, "total_matcher_count");
  Check(requirements.total_enum_entry_count == 4U, "total_enum_entry_count");
  const auto& framing_profiles = first_plan.FramingProfiles();
  const auto& pipelines = first_plan.Pipelines();
  const auto& messages = first_plan.Messages();
  const bool request_framing_reference_valid =
      pipelines[0].framing_profile_index < framing_profiles.size() &&
      framing_profiles[pipelines[0].framing_profile_index].id == "complete_record";
  Check(request_framing_reference_valid, "request_framing_reference");
  const bool request_message_reference_valid =
      pipelines[0].message_indices.size() == 1U &&
      pipelines[0].message_indices[0] < messages.size() &&
      messages[pipelines[0].message_indices[0]].id == "lab_command";
  Check(request_message_reference_valid, "request_message_reference");
  const bool response_message_reference_valid =
      pipelines[1].message_indices.size() == 1U &&
      pipelines[1].message_indices[0] < messages.size() &&
      messages[pipelines[1].message_indices[0]].id == "lab_report";
  Check(response_message_reference_valid, "response_message_reference");
  Check(first_plan.Messages()[0].id == "lab_command", "request_message_id");
  Check(first_plan.Messages()[0].frame_length_bytes == 13U, "request_frame_length");
  Check(first_plan.Messages()[0].fields.size() == 5U, "request_field_count");
  Check(first_plan.Messages()[0].fields[3].value_type == ValueType::BYTES, "request_bytes_field");
  Check(first_plan.Messages()[0].fields[4].value_type == ValueType::ENUM, "request_enum_field");
  Check(first_plan.Messages()[1].id == "lab_report", "response_message_id");
  Check(first_plan.Messages()[1].frame_length_bytes == 11U, "response_frame_length");
  Check(first_plan.Messages()[1].fields.size() == 5U, "response_field_count");
  Check(first_plan.Messages()[0].matchers[0].kind == MatcherKind::FRAME_LENGTH_EQUALS,
        "request_length_matcher");
  Check(first_plan.Messages()[0].matchers[1].kind == MatcherKind::FIXED_BYTES,
        "request_fixed_bytes_matcher");

  const auto& execution_layout = first_plan.GetExecutionResourceLayout();
  const auto& message_execution_plans = first_plan.MessageExecutionPlans();
  const auto& pipeline_execution_plans = first_plan.PipelineExecutionPlans();
  Check(execution_layout.max_fields_per_message == 5U, "execution_max_fields");
  Check(execution_layout.max_input_fields_per_message == 4U, "execution_max_inputs");
  Check(message_execution_plans.size() == 2U, "message_execution_count");
  Check(pipeline_execution_plans.size() == 2U, "pipeline_execution_count");
  if (message_execution_plans.size() == 2U) {
    const auto& request_execution = message_execution_plans[0];
    Check(request_execution.frame_size == 13U, "request_execution_frame_size");
    Check(request_execution.required_input_count == 4U, "request_execution_input_count");
    Check(request_execution.fixed_bytes.size() == 2U &&
              request_execution.fixed_bytes[0].offset == 2U &&
              request_execution.fixed_bytes[0].value == 0xA7U &&
              request_execution.fixed_bytes[1].offset == 3U &&
              request_execution.fixed_bytes[1].value == 0x31U,
          "request_fixed_bytes_normalized");
    Check(request_execution.fields.size() == 5U, "request_execution_field_count");
    if (request_execution.fields.size() == 5U) {
      Check(request_execution.fields[0].input_ordinal == 0U, "request_first_input_ordinal");
      Check(request_execution.fields[1].input_ordinal == (std::numeric_limits<std::size_t>::max)(),
            "request_constant_input_ordinal");
      Check(request_execution.fields[4].input_ordinal == 3U, "request_last_input_ordinal");
      Check(request_execution.fields[4].enum_values_count == 4U &&
                request_execution.fields[4].enum_lookup_count == 4U,
            "request_enum_execution_spans");
    }
    Check(request_execution.enum_raw_values.size() == 4U &&
              request_execution.enum_lookup_entries.size() == 4U &&
              request_execution.enum_lookup_entries[0].raw_value == 1U &&
              request_execution.enum_lookup_entries[0].entry_index == 0U &&
              request_execution.enum_lookup_entries[3].raw_value == 4U &&
              request_execution.enum_lookup_entries[3].entry_index == 3U,
          "request_enum_lookup_sorted_and_stable");
  }
  if (pipeline_execution_plans.size() == 2U) {
    const auto& request_pipeline_execution = pipeline_execution_plans[0];
    const auto& response_pipeline_execution = pipeline_execution_plans[1];
    Check(request_pipeline_execution.allowed_message_words.size() == 1U &&
              request_pipeline_execution.allowed_message_words[0] == 1U,
          "request_allowed_message_bitmap");
    Check(response_pipeline_execution.allowed_message_words.size() == 1U &&
              response_pipeline_execution.allowed_message_words[0] == 2U,
          "response_allowed_message_bitmap");
    Check(request_pipeline_execution.candidate_groups.size() == 1U &&
              request_pipeline_execution.candidate_groups[0].frame_size == 13U &&
              request_pipeline_execution.candidate_groups[0].message_indices.size() == 1U &&
              request_pipeline_execution.candidate_groups[0].message_indices[0] == 0U,
          "request_candidate_group");
    Check(response_pipeline_execution.candidate_groups.size() == 1U &&
              response_pipeline_execution.candidate_groups[0].frame_size == 11U &&
              response_pipeline_execution.candidate_groups[0].message_indices.size() == 1U &&
              response_pipeline_execution.candidate_groups[0].message_indices[0] == 1U,
          "response_candidate_group");
  }

  valid =
      ExpectSnapshotFragment(first_snapshot, "\"protocol_id\":\"synthetic_lab_exchange\"", error) &&
      valid;
  valid = ExpectSnapshotFragment(first_snapshot, "\"pipeline_count\":2", error) && valid;
  valid = ExpectSnapshotFragment(first_snapshot, "\"message_count\":2", error) && valid;
  valid = ExpectSnapshotFragment(first_snapshot, "\"total_field_count\":10", error) && valid;
  valid =
      ExpectSnapshotFragment(first_snapshot, "\"framing_profile_id\":\"complete_record\"", error) &&
      valid;
  valid =
      ExpectSnapshotFragment(first_snapshot, "\"message_ids\":[\"lab_command\"]", error) && valid;
  valid = ExpectSnapshotFragment(first_snapshot, "\"id\":\"lab_command\"", error) && valid;
  valid = ExpectSnapshotFragment(first_snapshot, "\"id\":\"lab_report\"", error) && valid;
  Check(first_snapshot == second_snapshot, "repeat_compile_snapshot_equivalence");
  Check(first_snapshot == expected_snapshot, "canonical_snapshot_byte_equivalence");

  if (!valid) {
    runner.Fail(kCaseId, error.str());
    return;
  }
  runner.Pass(kCaseId);
}

void RunUnicodeStringLengthCases(TestRunner& runner, const std::string& minimal_json) {
  const std::string original = "\"display_name\": \"最小完整记录协议\"";

  std::string valid_unicode = minimal_json;
  // “协”的 UTF-8 原始字节。这里验证的是严格 JSON 的字节数，不依赖 char8_t 转换。
  constexpr std::string_view kThreeBytes = "\xE5\x8D\x8F";
  const std::string valid_replacement = "\"display_name\": \"" + RepeatUtf8(kThreeBytes, 100U) + "\"";
  if (!ReplaceOnce(valid_unicode, original, valid_replacement)) {
    runner.Fail("structural_unicode_scalar_length_valid",
                "test mutation root display_name token was not found");
  } else {
    const CompileResult result = CompileJsonToPlan(valid_unicode);
    if (!result.Succeeded()) {
      runner.Fail("structural_unicode_scalar_length_valid",
                  "100 Unicode scalar values should satisfy maxLength=256");
    } else {
      runner.Pass("structural_unicode_scalar_length_valid");
    }
  }

  std::string oversized_unicode = minimal_json;
  const std::string oversized_replacement =
      "\"display_name\": \"" + RepeatUtf8(kThreeBytes, 257U) + "\"";
  if (!ReplaceOnce(oversized_unicode, original, oversized_replacement)) {
    runner.Fail("structural_unicode_scalar_length_exceeded",
                "test mutation root display_name token was not found");
  } else {
    RunFailureCase(runner, "structural_unicode_scalar_length_exceeded", oversized_unicode,
                   {CompileStage::STRUCTURAL, CompileError::INVALID_STRING_LENGTH,
                    std::string{"/display_name"}, std::string{"Unicode scalar count"}});
  }
}

void RunMinimalFixtureCase(TestRunner& runner, const std::filesystem::path& fixture_path) {
  constexpr std::string_view kCaseId = "valid_minimal_fixture";
  std::string input;
  std::string file_error;
  if (!ReadBinaryFile(fixture_path, input, file_error)) {
    runner.Fail(kCaseId, file_error);
    return;
  }
  const CompileResult result = CompileJsonToPlan(input);
  if (!result.Succeeded()) {
    std::ostringstream error;
    error << "minimal fixture did not compile";
    if (result.Diagnostic() != nullptr) {
      error << " stage=" << ToString(result.Diagnostic()->stage)
            << " code=" << ToString(result.Diagnostic()->code)
            << " pointer=" << result.Diagnostic()->json_pointer;
    }
    runner.Fail(kCaseId, error.str());
    return;
  }
  const auto& requirements = result.Plan()->GetResourceRequirements();
  if (result.Plan()->Messages().size() != 1U || requirements.total_field_count != 2U ||
      requirements.total_matcher_count != 2U) {
    runner.Fail(kCaseId, "unexpected minimal PlanBundle resource counts");
    return;
  }
  runner.Pass(kCaseId);
}

bool LoadFixtureOrFail(TestRunner& runner, std::string_view case_id,
                       const std::filesystem::path& path, std::string& output) {
  std::string error;
  if (ReadBinaryFile(path, output, error)) {
    return true;
  }
  runner.Fail(case_id, error);
  return false;
}

}  // namespace

int main(int argc, char** argv) {
  TestRunner runner;
  if (argc != 2) {
    runner.Fail("runner_arguments", "expected one relative test-data directory");
    return runner.Finish();
  }

  RunCapabilityStateCase(runner);
  RunCorruptedBudgetedDraftCase(runner);
#if !defined(PAE_ENABLE_SCHEMA_V05_COMPILER)
  RunDefaultBuilderV05GateCase(runner);
#endif
  RunPlanBuilderBitfieldDefenseCases(runner);
  RunPlanBuilderIntegrityDefenseCases(runner);
#if defined(PAE_ENABLE_SCHEMA_V07_LENGTH_COMPILER)
  RunPlanBuilderLengthDefenseCases(runner);
#endif
#if defined(PAE_ENABLE_SCHEMA_V08_VARIABLE_COMPILER)
  RunPlanBuilderVariableDefenseCases(runner);
#endif
#if defined(PAE_ENABLE_SCHEMA_V09_STREAM_FRAMING)
  RunPlanBuilderStreamDefenseCases(runner);
#endif
  RunPlanBuilderInt64DefenseCase(runner);
#if defined(PAE_ENABLE_SCHEMA_V10_ASCII_TEXT_CODEC)
  RunPlanBuilderAsciiTextDefenseCases(runner);
#if defined(PAE_ENABLE_SCHEMA_V11_ASCII_STREAM_FRAMING)
  RunPlanBuilderAsciiStreamDefenseCases(runner);
#endif
#endif
  RunPlanMemoryContractCases(runner);

  const std::filesystem::path data_root{argv[1]};
#if defined(PAE_ENABLE_SCHEMA_V05_COMPILER)
  RunDecimalCompilerCases(runner, data_root / "synthetic_decimal_compile_slice.pae.json",
                          data_root / "fixtures" / "valid" / "minimal_complete_record.pae.json");
#endif
  const std::filesystem::path fixture_root = data_root / "fixtures";
  const std::filesystem::path valid_fixture =
      fixture_root / "valid" / "minimal_complete_record.pae.json";

  RunSyntheticLabPlanCase(runner, data_root / "synthetic_lab_exchange_slice.pae.json",
                          data_root / "expected" / "synthetic_lab_exchange_slice.canonical.json");
  RunMinimalFixtureCase(runner, valid_fixture);

  std::string minimal_json;
  if (!LoadFixtureOrFail(runner, "load_minimal_fixture", valid_fixture, minimal_json)) {
    return runner.Finish();
  }
#if !defined(PAE_ENABLE_SCHEMA_V05_COMPILER)
  std::string disabled_v05 = minimal_json;
  if (!ReplaceOnce(disabled_v05, "\"schema_version\": \"0.1\"", "\"schema_version\": \"0.5\"")) {
    runner.Fail("decimal_v05_default_gate", "schema version mutation token was not found");
  } else {
    RunFailureCase(runner, "decimal_v05_default_gate", disabled_v05,
                   {CompileStage::STRUCTURAL, CompileError::INVALID_ENUM_VALUE,
                    std::string{"/schema_version"}, std::string{"not supported"}});
  }
#endif
  RunUnicodeStringLengthCases(runner, minimal_json);

  std::string bom_json{"\xEF\xBB\xBF", 3U};
  bom_json += minimal_json;
  RunFailureCase(runner, "input_utf8_bom", bom_json,
                 {CompileStage::INPUT_PROFILE, CompileError::UTF8_BOM_NOT_ALLOWED, std::string{},
                  std::nullopt});

  std::string invalid_utf8{"{\"x\":\""};
  invalid_utf8.push_back(static_cast<char>(0xC3U));
  invalid_utf8.append("(\"}");
  RunFailureCase(
      runner, "input_invalid_utf8", invalid_utf8,
      {CompileStage::INPUT_PROFILE, CompileError::INVALID_UTF8, std::string{}, std::nullopt});

  RunFailureCase(
      runner, "json_duplicate_key", "{\"x\":1,\"x\":2}",
      {CompileStage::JSON_RESOURCE, CompileError::DUPLICATE_KEY, std::string{"/x"}, std::nullopt});
  RunFailureCase(
      runner, "json_trailing_comma", "{\"schema_version\":\"0.1\",}",
      {CompileStage::JSON_SYNTAX, CompileError::JSON_SYNTAX_ERROR, std::string{}, std::nullopt});

  std::string fixture;
  if (LoadFixtureOrFail(runner, "structural_unknown_property",
                        fixture_root / "invalid" / "structural_unknown_property.pae.json",
                        fixture)) {
    RunFailureCase(runner, "structural_unknown_property", fixture,
                   {CompileStage::STRUCTURAL, CompileError::UNKNOWN_PROPERTY,
                    std::string{"/unexpected_property"}, std::nullopt});
  }

  std::string missing_property = minimal_json;
  if (!ReplaceOnce(missing_property, "\"source_ref\": \"SYNTHETIC:minimal_complete_record\",",
                   "")) {
    runner.Fail("structural_missing_property", "test mutation source_ref token was not found");
  } else {
    RunFailureCase(runner, "structural_missing_property", missing_property,
                   {CompileStage::STRUCTURAL, CompileError::MISSING_PROPERTY,
                    std::string{"/source_ref"}, std::nullopt});
  }

  std::string type_mismatch = minimal_json;
  if (!ReplaceOnce(type_mismatch, "\"protocol_id\": \"synthetic_minimal_protocol\"",
                   "\"protocol_id\": 7")) {
    runner.Fail("structural_type_mismatch", "test mutation protocol_id token was not found");
  } else {
    RunFailureCase(runner, "structural_type_mismatch", type_mismatch,
                   {CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                    std::string{"/protocol_id"}, std::nullopt});
  }

  if (LoadFixtureOrFail(runner, "structural_integer_fraction",
                        fixture_root / "invalid" / "structural_integer_fraction.pae.json",
                        fixture)) {
    RunFailureCase(runner, "structural_integer_fraction", fixture,
                   {CompileStage::STRUCTURAL, CompileError::INTEGER_NOT_EXACT,
                    std::string{"/messages/0/fields/0/wire/byte_offset"},
                    std::string{"fraction and exponent"}});
  }

  if (LoadFixtureOrFail(runner, "structural_unsigned_negative_zero",
                        fixture_root / "invalid" / "structural_unsigned_negative_zero.pae.json",
                        fixture)) {
    RunFailureCase(
        runner, "structural_unsigned_negative_zero", fixture,
        {CompileStage::STRUCTURAL, CompileError::INTEGER_OUT_OF_RANGE,
         std::string{"/messages/0/fields/0/wire/byte_offset"}, std::string{"negative token"}});
  }

  std::string duplicate_id = minimal_json;
  if (!ReplaceOnce(duplicate_id, "\"id\": \"message_type\"", "\"id\": \"payload_word\"")) {
    runner.Fail("domain_duplicate_id", "test mutation field ID was not found");
  } else {
    RunFailureCase(runner, "domain_duplicate_id", duplicate_id,
                   {CompileStage::DOMAIN_VALIDATION, CompileError::DUPLICATE_ID,
                    std::string{"/messages/0/fields/1/id"}, std::nullopt});
  }

  std::string constant_matcher_conflict = minimal_json;
  if (!ReplaceOnce(constant_matcher_conflict, "\"bytes\": \"00 01\"", "\"bytes\": \"00 02\"")) {
    runner.Fail("domain_constant_matcher_conflict",
                "test mutation fixed matcher bytes token was not found");
  } else {
    RunFailureCase(
        runner, "domain_constant_matcher_conflict", constant_matcher_conflict,
        {CompileStage::DOMAIN_VALIDATION, CompileError::MATCHER_CONFLICT,
         std::string{"/messages/0/fields/1/encode/value"}, std::string{"constant field bytes"}});
  }

  std::string ambiguous_matcher = minimal_json;
  std::string ambiguous_mutation_error;
  if (!MakeAmbiguousMatcherInput(ambiguous_matcher, ambiguous_mutation_error)) {
    runner.Fail("domain_ambiguous_matcher", ambiguous_mutation_error);
  } else {
    RunFailureCase(runner, "domain_ambiguous_matcher", ambiguous_matcher,
                   {CompileStage::DOMAIN_VALIDATION, CompileError::AMBIGUOUS_MATCHER,
                    std::string{"/pipelines/0/message_ids/1"},
                    std::string{"intersects an earlier message matcher"}});
  }

  if (LoadFixtureOrFail(runner, "domain_missing_framing_reference",
                        fixture_root / "invalid" / "domain_missing_framing_reference.pae.json",
                        fixture)) {
    RunFailureCase(runner, "domain_missing_framing_reference", fixture,
                   {CompileStage::DOMAIN_VALIDATION, CompileError::UNKNOWN_REFERENCE,
                    std::string{"/pipelines/0/input_framing_profile_id"}, std::nullopt});
  }

  if (LoadFixtureOrFail(runner, "domain_direction_mismatch",
                        fixture_root / "invalid" / "domain_direction_mismatch.pae.json", fixture)) {
    RunFailureCase(runner, "domain_direction_mismatch", fixture,
                   {CompileStage::DOMAIN_VALIDATION, CompileError::DIRECTION_MISMATCH,
                    std::string{"/pipelines/0/message_ids/0"}, std::nullopt});
  }

  if (LoadFixtureOrFail(runner, "domain_field_overlap",
                        fixture_root / "invalid" / "domain_field_overlap.pae.json", fixture)) {
    RunFailureCase(runner, "domain_field_overlap", fixture,
                   {CompileStage::DOMAIN_VALIDATION, CompileError::FIELD_OVERLAP,
                    std::string{"/messages/0/fields/1"}, std::nullopt});
  }

  if (LoadFixtureOrFail(runner, "domain_frame_not_fully_defined",
                        fixture_root / "invalid" / "domain_frame_not_fully_defined.pae.json",
                        fixture)) {
    RunFailureCase(runner, "domain_frame_not_fully_defined", fixture,
                   {CompileStage::DOMAIN_VALIDATION, CompileError::FRAME_NOT_FULLY_DEFINED,
                    std::string{"/messages/0"}, std::string{"define every frame byte"}});
  }

  std::string out_of_bounds = minimal_json;
  if (!ReplaceOnce(out_of_bounds, "\"frame_length_bytes\": 4", "\"frame_length_bytes\": 1")) {
    runner.Fail("domain_field_out_of_bounds",
                "test mutation frame_length_bytes token was not found");
  } else {
    RunFailureCase(runner, "domain_field_out_of_bounds", out_of_bounds,
                   {CompileStage::DOMAIN_VALIDATION, CompileError::FIELD_OUT_OF_BOUNDS,
                    std::string{"/messages/0/fields/0/wire"}, std::nullopt});
  }

  std::string oversized_input((4U * 1024U * 1024U) + 1U, ' ');
  RunFailureCase(runner, "resource_input_hard_limit", oversized_input,
                 {CompileStage::INPUT_PROFILE, CompileError::INPUT_LIMIT_EXCEEDED, std::string{},
                  std::nullopt});

  return runner.Finish();
}
