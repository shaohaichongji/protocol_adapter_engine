#include "config_compiler.h"
#include <yyjson.h>
#include <algorithm>
#include <cstdint>
#include <limits>
#include <utility>
#include <memory>
#include <new>
#include <unordered_set>
#include "protocol_metadata_internal.h"
#include "validation_pipeline_internal.h"
#include "schema_parser_internal.h"
#include "compiler_diagnostic_internal.h"
#include "schema_reader_internal.h"

namespace pae::config_compiler {

using namespace compiler_internal;

namespace {

// 保留数字原始 Token，结构解析再做精确整数检查，避免先转浮点丢失大整数信息。
constexpr yyjson_read_flag kReadFlags = YYJSON_READ_NUMBER_AS_RAW;

// 输入/DOM 审计硬上限，与后续 resource_profile 的不可变 Plan 预算分别执行。
struct JsonAuditLimits {
  std::size_t max_input_bytes = 4U * 1024U * 1024U;
  std::size_t max_parser_memory_bytes = 64U * 1024U * 1024U;
  std::size_t max_depth = 64U;
  std::size_t max_nodes = 524288U;
  std::size_t max_object_members = 4096U;
  std::size_t max_array_elements = 16384U;
  std::size_t max_string_bytes = 64U * 1024U;
  std::size_t max_number_token_bytes = 128U;
  std::size_t max_total_decoded_string_bytes = kCompilerDecodedStringHardLimitBytes;
};

struct JsonAuditStats {
  std::size_t node_count = 0U;
  std::size_t max_depth = 0U;
  std::size_t total_decoded_string_bytes = 0U;
};

struct DocumentDeleter {
  void operator()(yyjson_doc* document) const noexcept { yyjson_doc_free(document); }
};

using DocumentPtr = std::unique_ptr<yyjson_doc, DocumentDeleter>;

CompileResult Reject(CompileStage stage, CompileError code, std::string json_pointer,
                     std::string detail, std::optional<std::size_t> byte_offset = std::nullopt) {
  return CompileResult::Failure(
      CompileDiagnostic{stage, code, std::move(json_pointer), byte_offset, std::move(detail)});
}

bool IsHexDigit(char character) noexcept {
  return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f') ||
         (character >= 'A' && character <= 'F');
}

std::uint16_t ParseHexQuad(std::string_view input, std::size_t offset) noexcept {
  std::uint16_t result = 0U;
  for (std::size_t index = 0U; index < 4U; ++index) {
    const char character = input[offset + index];
    result = static_cast<std::uint16_t>(result << 4U);
    if (character >= '0' && character <= '9') {
      result = static_cast<std::uint16_t>(result + static_cast<std::uint16_t>(character - '0'));
    } else if (character >= 'a' && character <= 'f') {
      result =
          static_cast<std::uint16_t>(result + static_cast<std::uint16_t>(character - 'a' + 10));
    } else {
      result =
          static_cast<std::uint16_t>(result + static_cast<std::uint16_t>(character - 'A' + 10));
    }
  }
  return result;
}

// 先限制输入、UTF-8、嵌套和代理对；这是字符串感知预检，不替代 yyjson 完整语法解析。
bool RunStrictPrecheck(std::string_view input, const JsonAuditLimits& limits,
                       CompileDiagnostic& diagnostic) {
  if (input.empty()) {
    return SetDiagnostic(diagnostic, CompileStage::INPUT_PROFILE, CompileError::EMPTY_INPUT, "",
                         "configuration input is empty");
  }
  if (input.size() > limits.max_input_bytes) {
    return SetDiagnostic(diagnostic, CompileStage::INPUT_PROFILE,
                         CompileError::INPUT_LIMIT_EXCEEDED, "",
                         "configuration input exceeds the draft hard limit");
  }
  if (input.size() >= 3U && static_cast<unsigned char>(input[0]) == 0xEFU &&
      static_cast<unsigned char>(input[1]) == 0xBBU &&
      static_cast<unsigned char>(input[2]) == 0xBFU) {
    return SetDiagnostic(diagnostic, CompileStage::INPUT_PROFILE,
                         CompileError::UTF8_BOM_NOT_ALLOWED, "", "UTF-8 BOM is not allowed", 0U);
  }

  std::size_t utf8_error = 0U;
  if (!ValidateUtf8(input, utf8_error)) {
    return SetDiagnostic(diagnostic, CompileStage::INPUT_PROFILE, CompileError::INVALID_UTF8, "",
                         "input is not strict UTF-8", utf8_error);
  }

  bool in_string = false;
  std::size_t depth = 0U;
  for (std::size_t index = 0U; index < input.size(); ++index) {
    const char character = input[index];
    if (!in_string) {
      if (character == '"') {
        in_string = true;
      } else if (character == '{' || character == '[') {
        ++depth;
        if (depth > limits.max_depth) {
          return SetDiagnostic(diagnostic, CompileStage::INPUT_PROFILE,
                               CompileError::NESTING_DEPTH_LIMIT_EXCEEDED, "",
                               "JSON nesting exceeds the draft hard limit", index);
        }
      } else if ((character == '}' || character == ']') && depth != 0U) {
        --depth;
      }
      continue;
    }

    if (character == '"') {
      in_string = false;
      continue;
    }
    if (character != '\\') {
      continue;
    }
    if (index + 1U >= input.size()) {
      break;
    }
    const char escape = input[index + 1U];
    if (escape != 'u') {
      ++index;
      continue;
    }
    if (index + 5U >= input.size() || !IsHexDigit(input[index + 2U]) ||
        !IsHexDigit(input[index + 3U]) || !IsHexDigit(input[index + 4U]) ||
        !IsHexDigit(input[index + 5U])) {
      continue;
    }
    const std::uint16_t first = ParseHexQuad(input, index + 2U);
    if (first >= 0xD800U && first <= 0xDBFFU) {
      if (index + 11U >= input.size() || input[index + 6U] != '\\' || input[index + 7U] != 'u' ||
          !IsHexDigit(input[index + 8U]) || !IsHexDigit(input[index + 9U]) ||
          !IsHexDigit(input[index + 10U]) || !IsHexDigit(input[index + 11U])) {
        return SetDiagnostic(diagnostic, CompileStage::INPUT_PROFILE,
                             CompileError::INVALID_UNICODE_ESCAPE, "",
                             "high surrogate must be followed by a low surrogate", index);
      }
      const std::uint16_t second = ParseHexQuad(input, index + 8U);
      if (second < 0xDC00U || second > 0xDFFFU) {
        return SetDiagnostic(diagnostic, CompileStage::INPUT_PROFILE,
                             CompileError::INVALID_UNICODE_ESCAPE, "",
                             "high surrogate must be followed by a low surrogate", index);
      }
      index += 11U;
    } else if (first >= 0xDC00U && first <= 0xDFFFU) {
      return SetDiagnostic(diagnostic, CompileStage::INPUT_PROFILE,
                           CompileError::INVALID_UNICODE_ESCAPE, "",
                           "isolated low surrogate is not allowed", index);
    } else {
      index += 5U;
    }
  }
  return true;
}

bool AddStringBudget(std::size_t length, const JsonAuditLimits& limits, JsonAuditStats& stats,
                     std::string_view pointer, CompileDiagnostic& diagnostic) {
  if (length > limits.max_string_bytes) {
    return SetDiagnostic(diagnostic, CompileStage::JSON_RESOURCE,
                         CompileError::STRING_LIMIT_EXCEEDED, std::string(pointer),
                         "decoded string exceeds the draft hard limit");
  }
  if (length >
      limits.max_total_decoded_string_bytes -
          (std::min)(stats.total_decoded_string_bytes, limits.max_total_decoded_string_bytes)) {
    return SetDiagnostic(diagnostic, CompileStage::JSON_RESOURCE,
                         CompileError::DECODED_STRING_BUDGET_EXCEEDED, std::string(pointer),
                         "total decoded string bytes exceed the draft hard limit");
  }
  stats.total_decoded_string_bytes += length;
  return true;
}

// 遍历已解析 DOM 检查深度、节点及字符串预算；对象键也计入解码字符串总量。
// 重复键按解码后的键名拒绝，不能依赖后续属性查询的覆盖或首项行为。
bool AuditJsonValue(yyjson_val* value, std::size_t depth, std::string& pointer,
                    const JsonAuditLimits& limits, JsonAuditStats& stats,
                    CompileDiagnostic& diagnostic) {
  if (depth > limits.max_depth) {
    return SetDiagnostic(diagnostic, CompileStage::JSON_RESOURCE,
                         CompileError::NESTING_DEPTH_LIMIT_EXCEEDED, pointer,
                         "parsed JSON nesting exceeds the draft hard limit");
  }
  if (stats.node_count >= limits.max_nodes) {
    return SetDiagnostic(diagnostic, CompileStage::JSON_RESOURCE,
                         CompileError::JSON_NODE_LIMIT_EXCEEDED, pointer,
                         "parsed JSON node count exceeds the draft hard limit");
  }
  ++stats.node_count;
  stats.max_depth = (std::max)(stats.max_depth, depth);

  if (yyjson_is_raw(value)) {
    if (yyjson_get_len(value) > limits.max_number_token_bytes) {
      return SetDiagnostic(diagnostic, CompileStage::JSON_RESOURCE,
                           CompileError::NUMBER_TOKEN_LIMIT_EXCEEDED, pointer,
                           "number token exceeds the draft hard limit");
    }
    return true;
  }
  if (yyjson_is_str(value)) {
    return AddStringBudget(yyjson_get_len(value), limits, stats, pointer, diagnostic);
  }
  if (yyjson_is_arr(value)) {
    const std::size_t count = yyjson_arr_size(value);
    if (count > limits.max_array_elements) {
      return SetDiagnostic(diagnostic, CompileStage::JSON_RESOURCE,
                           CompileError::ARRAY_ELEMENT_LIMIT_EXCEEDED, pointer,
                           "array element count exceeds the draft hard limit");
    }
    yyjson_arr_iter iterator;
    yyjson_arr_iter_init(value, &iterator);
    std::size_t index = 0U;
    while (yyjson_val* element = yyjson_arr_iter_next(&iterator)) {
      const std::size_t old_size = pointer.size();
      AppendJsonPointerToken(std::to_string(index), pointer);
      if (!AuditJsonValue(element, depth + 1U, pointer, limits, stats, diagnostic)) {
        return false;
      }
      pointer.resize(old_size);
      ++index;
    }
    return true;
  }
  if (yyjson_is_obj(value)) {
    const std::size_t count = yyjson_obj_size(value);
    if (count > limits.max_object_members) {
      return SetDiagnostic(diagnostic, CompileStage::JSON_RESOURCE,
                           CompileError::OBJECT_MEMBER_LIMIT_EXCEEDED, pointer,
                           "object member count exceeds the draft hard limit");
    }

    std::unordered_set<std::string> keys;
    keys.reserve(count);
    yyjson_obj_iter key_iterator;
    yyjson_obj_iter_init(value, &key_iterator);
    while (yyjson_val* key = yyjson_obj_iter_next(&key_iterator)) {
      const std::string_view key_view{yyjson_get_str(key), yyjson_get_len(key)};
      const std::size_t old_size = pointer.size();
      AppendJsonPointerToken(key_view, pointer);
      if (!AddStringBudget(key_view.size(), limits, stats, pointer, diagnostic)) {
        return false;
      }
      const bool inserted = keys.emplace(key_view).second;
      if (!inserted) {
        return SetDiagnostic(diagnostic, CompileStage::JSON_RESOURCE, CompileError::DUPLICATE_KEY,
                             pointer, "duplicate object key is not allowed");
      }
      pointer.resize(old_size);
    }

    yyjson_obj_iter value_iterator;
    yyjson_obj_iter_init(value, &value_iterator);
    while (yyjson_val* key = yyjson_obj_iter_next(&value_iterator)) {
      yyjson_val* child = yyjson_obj_iter_get_val(key);
      const std::size_t old_size = pointer.size();
      AppendJsonPointerToken(std::string_view{yyjson_get_str(key), yyjson_get_len(key)}, pointer);
      if (!AuditJsonValue(child, depth + 1U, pointer, limits, stats, diagnostic)) {
        return false;
      }
      pointer.resize(old_size);
    }
  }
  return true;
}

}  // namespace

static ResourceBudgetResult CompileJsonToBudgetedSchema(
    std::string_view json_bytes, std::optional<std::size_t> plan_memory_limit) {
  // 1. 先检查输入，再按解析器给出的内存上界申请固定大小的池。
  // 编排顺序：输入预检 → 有界 DOM/审计 → 自有 IR → 领域凭证 → 预算凭证。
  const JsonAuditLimits limits;
  CompileDiagnostic diagnostic;
  if (!RunStrictPrecheck(json_bytes, limits, diagnostic)) {
    return ResourceBudgetResult::Failure(std::move(diagnostic));
  }

  // parser_pool 先构造、document 后构造，作用域退出先释放 DOM 再释放其解析池。
  // BuildSchemaIr 已复制字符串/数组，作用域外的领域和预算阶段不借用输入或 DOM。
  SchemaIr schema;
  {
    const std::size_t parser_memory_bytes =
        yyjson_read_max_memory_usage(json_bytes.size(), kReadFlags);
    if (parser_memory_bytes == 0U || parser_memory_bytes > limits.max_parser_memory_bytes) {
      return ResourceBudgetResult::Failure(CompileDiagnostic{
          CompileStage::JSON_RESOURCE, CompileError::JSON_PARSER_MEMORY_LIMIT_EXCEEDED, "",
          std::nullopt, "yyjson candidate memory upper bound exceeds the 64 MiB hard limit"});
    }
    std::unique_ptr<unsigned char[]> parser_pool{
        new (std::nothrow) unsigned char[parser_memory_bytes]};
    if (parser_pool == nullptr) {
      return ResourceBudgetResult::Failure(CompileDiagnostic{
          CompileStage::JSON_RESOURCE, CompileError::JSON_ALLOCATION_FAILED, "", std::nullopt,
          "failed to reserve the bounded yyjson candidate memory pool"});
    }
    yyjson_alc parser_allocator{};
    if (!yyjson_alc_pool_init(&parser_allocator, parser_pool.get(), parser_memory_bytes)) {
      return ResourceBudgetResult::Failure(CompileDiagnostic{
          CompileStage::JSON_RESOURCE, CompileError::JSON_ALLOCATION_FAILED, "", std::nullopt,
          "failed to initialize the bounded yyjson candidate memory pool"});
    }

    yyjson_read_err error{};
    DocumentPtr document{yyjson_read_opts(const_cast<char*>(json_bytes.data()), json_bytes.size(),
                                          kReadFlags, &parser_allocator, &error)};
    if (document == nullptr) {
      const bool allocation_failure = error.code == YYJSON_READ_ERROR_MEMORY_ALLOCATION;
      return ResourceBudgetResult::Failure(CompileDiagnostic{
          allocation_failure ? CompileStage::JSON_RESOURCE : CompileStage::JSON_SYNTAX,
          allocation_failure ? CompileError::JSON_ALLOCATION_FAILED
                             : CompileError::JSON_SYNTAX_ERROR,
          "", allocation_failure ? std::nullopt : std::optional<std::size_t>{error.pos},
          allocation_failure ? "yyjson candidate allocation failed"
                             : "yyjson candidate rejected JSON syntax"});
    }
    yyjson_val* root = yyjson_doc_get_root(document.get());
    if (root == nullptr) {
      return ResourceBudgetResult::Failure(
          CompileDiagnostic{CompileStage::JSON_SYNTAX, CompileError::JSON_SYNTAX_ERROR, "",
                            std::nullopt, "yyjson candidate produced no root value"});
    }

    // 2. 先审计整棵树，再读取字段。离开此作用域时先销毁文档，再释放池。
    JsonAuditStats stats;
    std::string pointer;
    if (!AuditJsonValue(root, 1U, pointer, limits, stats, diagnostic) ||
        !BuildSchemaIr(root, schema, diagnostic)) {
      return ResourceBudgetResult::Failure(std::move(diagnostic));
    }
  }

  // 3. 先检查字段之间的关系，再核算资源，任何一步失败都保留原诊断。
  DomainValidationResult validated = DomainValidator::Validate(std::move(schema));
  if (!validated.Succeeded()) {
    return ResourceBudgetResult::Failure(std::move(validated).TakeDiagnostic());
  }

  return plan_memory_limit.has_value()
             ? ResourceBudgetValidator::ValidateForTest(std::move(validated).TakeCapability(),
                                                        *plan_memory_limit)
             : ResourceBudgetValidator::Validate(std::move(validated).TakeCapability());
}

CompileResult CompileJsonToPlanImpl(std::string_view json_bytes,
                                    std::optional<std::size_t> plan_memory_limit) {
  try {
    ResourceBudgetResult budgeted = CompileJsonToBudgetedSchema(json_bytes, plan_memory_limit);
    if (!budgeted.Succeeded()) {
      return CompileResult::Failure(std::move(budgeted).TakeDiagnostic());
    }

    PlanDraftAssemblyResult assembled =
        PlanDraftAssembler::Assemble(std::move(budgeted).TakeCapability());
    if (!assembled.Succeeded()) {
      return CompileResult::Failure(std::move(assembled).TakeDiagnostic());
    }
    return FreezeBudgetedPlanDraft(std::move(assembled).TakeCapability());
  } catch (const std::bad_alloc&) {
    return Reject(CompileStage::INTERNAL, CompileError::COMPILER_ALLOCATION_FAILED, "",
                  "memory allocation failed during configuration compilation");
  } catch (...) {
    return Reject(CompileStage::INTERNAL, CompileError::INTERNAL_CONTRACT_VIOLATION, "",
                  "unexpected exception escaped an internal compiler stage");
  }
}

CompileResult CompileJsonToPlan(std::string_view json_bytes) {
  return CompileJsonToPlanImpl(json_bytes, std::nullopt);
}

std::size_t JsonParserPoolUpperBoundForTest(std::size_t input_size) noexcept {
  return yyjson_read_max_memory_usage(input_size, kReadFlags);
}

CompileProtocolArtifactsResult CompileJsonToPlanWithMetadata(
    std::string_view json_bytes, std::size_t description_memory_limit_bytes) {
  try {
    ResourceBudgetResult budgeted = CompileJsonToBudgetedSchema(json_bytes, std::nullopt);
    if (!budgeted.Succeeded()) {
      return CompileProtocolArtifactsResult::Failure(std::move(budgeted).TakeDiagnostic());
    }
    BudgetedSchemaIr budgeted_capability = std::move(budgeted).TakeCapability();
    ProtocolMetadataStorage metadata;
    CompileDiagnostic diagnostic;
    if (!ProtocolMetadataBuilder::Build(budgeted_capability, description_memory_limit_bytes,
                                        metadata, diagnostic)) {
      return CompileProtocolArtifactsResult::Failure(std::move(diagnostic));
    }
    PlanDraftAssemblyResult assembled =
        PlanDraftAssembler::Assemble(std::move(budgeted_capability));
    if (!assembled.Succeeded()) {
      return CompileProtocolArtifactsResult::Failure(std::move(assembled).TakeDiagnostic());
    }
    if (!ProtocolMetadataPlanFreezeAllowedForTest(diagnostic)) {
      return CompileProtocolArtifactsResult::Failure(std::move(diagnostic));
    }
    CompileResult frozen = FreezeBudgetedPlanDraft(std::move(assembled).TakeCapability());
    if (!frozen.Succeeded()) {
      return CompileProtocolArtifactsResult::Failure(*frozen.Diagnostic());
    }
    protocol_plan::PlanOwner plan = std::move(frozen).TakePlan();
    if (!ProtocolMetadataBuilder::Audit(*plan, metadata, diagnostic)) {
      return CompileProtocolArtifactsResult::Failure(std::move(diagnostic));
    }
    return CompileProtocolArtifactsResult::Success(std::move(plan), std::move(metadata));
  } catch (const std::bad_alloc&) {
    return CompileProtocolArtifactsResult::Failure(CompileDiagnostic{
        CompileStage::INTERNAL, CompileError::COMPILER_ALLOCATION_FAILED, "", std::nullopt,
        "memory allocation failed during protocol metadata compilation"});
  } catch (...) {
    return CompileProtocolArtifactsResult::Failure(CompileDiagnostic{
        CompileStage::INTERNAL, CompileError::INTERNAL_CONTRACT_VIOLATION, "", std::nullopt,
        "unexpected exception escaped an internal protocol metadata compiler stage"});
  }
}

CompileResult CompileJsonToPlanWithPlanMemoryLimitForTest(std::string_view json_bytes,
                                                          std::size_t plan_memory_limit_bytes) {
  return CompileJsonToPlanImpl(json_bytes, plan_memory_limit_bytes);
}

}  // namespace pae::config_compiler
