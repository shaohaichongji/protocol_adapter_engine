#include "pae/compiler.h"
#include "pae/version.h"

#include <utility>

#include "../config_compiler/config_compiler.h"
#include "compiled_state_internal.h"

// 公开编译 facade 的实现边界：调用内部编译链，映射诊断，再以共享冻结状态发布 owner。
// metadata 查询只投影已冻结的 Plan/描述，不重新解析 JSON，也不调用 Codec 或网络。
// 领域校验、资源估算和 Arena 冻结仍在内部模块；本文件不成为第二套编译器。
namespace pae {
namespace {

namespace internal = config_compiler;
namespace plan = protocol_plan;

// 内外枚举逐项映射；未知阶段/错误失败关闭为内部契约问题，不暴露底层枚举整数。
CompileStage MapStage(internal::CompileStage stage) noexcept {
  switch (stage) {
    case internal::CompileStage::INPUT_PROFILE:
      return CompileStage::INPUT_PROFILE;
    case internal::CompileStage::JSON_SYNTAX:
      return CompileStage::JSON_SYNTAX;
    case internal::CompileStage::JSON_RESOURCE:
      return CompileStage::JSON_RESOURCE;
    case internal::CompileStage::STRUCTURAL:
      return CompileStage::STRUCTURAL;
    case internal::CompileStage::DOMAIN_VALIDATION:
      return CompileStage::DOMAIN_VALIDATION;
    case internal::CompileStage::RESOURCE_BUDGET:
      return CompileStage::RESOURCE_BUDGET;
    case internal::CompileStage::PLAN_BUILD:
      return CompileStage::PLAN_BUILD;
    case internal::CompileStage::INTERNAL:
      return CompileStage::INTERNAL;
  }
  return CompileStage::INTERNAL;
}

CompileError MapError(internal::CompileError error) noexcept {
#define PAE_MAP_COMPILE_ERROR(name)  \
  case internal::CompileError::name: \
    return CompileError::name
  switch (error) {
    PAE_MAP_COMPILE_ERROR(NONE);
    PAE_MAP_COMPILE_ERROR(EMPTY_INPUT);
    PAE_MAP_COMPILE_ERROR(INPUT_LIMIT_EXCEEDED);
    PAE_MAP_COMPILE_ERROR(UTF8_BOM_NOT_ALLOWED);
    PAE_MAP_COMPILE_ERROR(INVALID_UTF8);
    PAE_MAP_COMPILE_ERROR(INVALID_UNICODE_ESCAPE);
    PAE_MAP_COMPILE_ERROR(NESTING_DEPTH_LIMIT_EXCEEDED);
    PAE_MAP_COMPILE_ERROR(JSON_SYNTAX_ERROR);
    PAE_MAP_COMPILE_ERROR(JSON_ALLOCATION_FAILED);
    PAE_MAP_COMPILE_ERROR(JSON_PARSER_MEMORY_LIMIT_EXCEEDED);
    PAE_MAP_COMPILE_ERROR(JSON_NODE_LIMIT_EXCEEDED);
    PAE_MAP_COMPILE_ERROR(OBJECT_MEMBER_LIMIT_EXCEEDED);
    PAE_MAP_COMPILE_ERROR(ARRAY_ELEMENT_LIMIT_EXCEEDED);
    PAE_MAP_COMPILE_ERROR(STRING_LIMIT_EXCEEDED);
    PAE_MAP_COMPILE_ERROR(DECODED_STRING_BUDGET_EXCEEDED);
    PAE_MAP_COMPILE_ERROR(NUMBER_TOKEN_LIMIT_EXCEEDED);
    PAE_MAP_COMPILE_ERROR(DUPLICATE_KEY);
    PAE_MAP_COMPILE_ERROR(ROOT_MUST_BE_OBJECT);
    PAE_MAP_COMPILE_ERROR(MISSING_PROPERTY);
    PAE_MAP_COMPILE_ERROR(UNKNOWN_PROPERTY);
    PAE_MAP_COMPILE_ERROR(TYPE_MISMATCH);
    PAE_MAP_COMPILE_ERROR(INVALID_STRING_LENGTH);
    PAE_MAP_COMPILE_ERROR(INVALID_ID);
    PAE_MAP_COMPILE_ERROR(INVALID_ENUM_VALUE);
    PAE_MAP_COMPILE_ERROR(INTEGER_NOT_EXACT);
    PAE_MAP_COMPILE_ERROR(INTEGER_OUT_OF_RANGE);
    PAE_MAP_COMPILE_ERROR(INVALID_HEX_BYTES);
    PAE_MAP_COMPILE_ERROR(EMPTY_ARRAY);
    PAE_MAP_COMPILE_ERROR(UNSUPPORTED_FEATURE);
    PAE_MAP_COMPILE_ERROR(DUPLICATE_ID);
    PAE_MAP_COMPILE_ERROR(DUPLICATE_REFERENCE);
    PAE_MAP_COMPILE_ERROR(UNKNOWN_REFERENCE);
    PAE_MAP_COMPILE_ERROR(DIRECTION_MISMATCH);
    PAE_MAP_COMPILE_ERROR(FIELD_OUT_OF_BOUNDS);
    PAE_MAP_COMPILE_ERROR(FIELD_OVERLAP);
    PAE_MAP_COMPILE_ERROR(FRAME_NOT_FULLY_DEFINED);
    PAE_MAP_COMPILE_ERROR(VALUE_NOT_REPRESENTABLE);
    PAE_MAP_COMPILE_ERROR(MATCHER_OUT_OF_BOUNDS);
    PAE_MAP_COMPILE_ERROR(MATCHER_CONFLICT);
    PAE_MAP_COMPILE_ERROR(INTEGRITY_RANGE_OUT_OF_BOUNDS);
    PAE_MAP_COMPILE_ERROR(INTEGRITY_STORAGE_OUT_OF_BOUNDS);
    PAE_MAP_COMPILE_ERROR(INTEGRITY_SELF_INCLUDED);
    PAE_MAP_COMPILE_ERROR(INTEGRITY_STORAGE_CONFLICT);
    PAE_MAP_COMPILE_ERROR(AMBIGUOUS_MATCHER);
    PAE_MAP_COMPILE_ERROR(RESOURCE_LIMIT_EXCEEDED);
    PAE_MAP_COMPILE_ERROR(COMPILER_ALLOCATION_FAILED);
    PAE_MAP_COMPILE_ERROR(INTERNAL_CONTRACT_VIOLATION);
    PAE_MAP_COMPILE_ERROR(ASCII_LITERAL_INVALID);
    PAE_MAP_COMPILE_ERROR(ASCII_CONTROL_BYTE_INVALID);
    PAE_MAP_COMPILE_ERROR(ASCII_FIELD_LENGTH_INVALID);
    PAE_MAP_COMPILE_ERROR(ASCII_FIELD_REFERENCE_INVALID);
    PAE_MAP_COMPILE_ERROR(ASCII_FIELD_BOUNDARY_AMBIGUOUS);
    PAE_MAP_COMPILE_ERROR(ASCII_TEMPLATE_EMPTY);
    PAE_MAP_COMPILE_ERROR(ASCII_STREAM_TERMINATOR_INVALID);
    PAE_MAP_COMPILE_ERROR(ASCII_STREAM_BOUNDARY_UNPROVEN);
    PAE_MAP_COMPILE_ERROR(ASCII_STREAM_PROFILE_MISMATCH);
  }
#undef PAE_MAP_COMPILE_ERROR
  return CompileError::INTERNAL_CONTRACT_VIOLATION;
}

// 内部 UI_DESCRIPTION 名称映射为公开 METADATA；描述存储不是 Qt 或 UI 对象。
ResourceKind MapResourceKind(internal::ResourceKind kind) noexcept {
  switch (kind) {
    case internal::ResourceKind::NONE:
      return ResourceKind::NONE;
    case internal::ResourceKind::PLAN_ACCOUNTED_MEMORY:
      return ResourceKind::PLAN_ACCOUNTED_MEMORY;
    case internal::ResourceKind::UI_DESCRIPTION_ACCOUNTED_MEMORY:
      return ResourceKind::METADATA_ACCOUNTED_MEMORY;
  }
  return ResourceKind::NONE;
}

ResourceProfile MapResourceProfile(plan::ResourceProfile profile) noexcept {
  switch (profile) {
    case plan::ResourceProfile::DESKTOP:
      return ResourceProfile::DESKTOP;
    case plan::ResourceProfile::CONSTRAINED:
      return ResourceProfile::CONSTRAINED;
  }
  return ResourceProfile::DESKTOP;
}

// 复制自有诊断，保留节点定位、可选字节偏移及预算事实；不是借用内部结果的字符串。
// 枚举映射 noexcept 不代表整条映射无异常：字符串复制仍可能抛分配异常。
CompileDiagnostic MapDiagnostic(const internal::CompileDiagnostic& source) {
  CompileDiagnostic output;
  output.stage = MapStage(source.stage);
  output.code = MapError(source.code);
  output.json_pointer = source.json_pointer;
  output.byte_offset = source.byte_offset;
  output.detail = source.detail;
  output.resource_kind = MapResourceKind(source.resource_kind);
  output.required_bytes = source.required_bytes;
  output.limit_bytes = source.limit_bytes;
  output.resource_profile = MapResourceProfile(source.resource_profile);
  return output;
}

}  // namespace

const char* LibraryVersion() noexcept { return kPublicApiVersion.data(); }

// facade move-only，移动其 Impl owner；执行对象另有强引用，不借用外部 facade 的地址。
// metadata string_view 仍按外部 owner 契约使用，不能因某执行对象存活就沿用过期视图。
CompiledProtocol::CompiledProtocol() noexcept = default;

CompiledProtocol::CompiledProtocol(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}

CompiledProtocol::CompiledProtocol(CompiledProtocol&& other) noexcept = default;

CompiledProtocol& CompiledProtocol::operator=(CompiledProtocol&& other) noexcept = default;

CompiledProtocol::~CompiledProtocol() = default;

// 同时要求 Plan 与描述存在；空对象或移走 Impl 的对象不提供有效查询。
bool CompiledProtocol::HasValue() const noexcept {
  return impl_ != nullptr && impl_->state && impl_->state->Artifacts().Plan() != nullptr &&
         !impl_->state->Artifacts().Description().empty();
}

// 公开结果的正常构造为成功 owner 或失败诊断；自定义移动会清除源结果的成功标记与诊断。
CompileResult::CompileResult(CompiledProtocol compiled) noexcept
    : succeeded_(compiled.HasValue()), compiled_(std::move(compiled)) {}

CompileResult::CompileResult(CompileDiagnostic diagnostic) noexcept
    : diagnostic_(std::move(diagnostic)) {}

CompileResult::CompileResult(CompileResult&& other) noexcept
    : succeeded_(other.succeeded_),
      compiled_(std::move(other.compiled_)),
      diagnostic_(std::move(other.diagnostic_)) {
  other.succeeded_ = false;
  other.diagnostic_.reset();
}

CompileResult& CompileResult::operator=(CompileResult&& other) noexcept {
  if (this != &other) {
    succeeded_ = other.succeeded_;
    compiled_ = std::move(other.compiled_);
    diagnostic_ = std::move(other.diagnostic_);
    other.succeeded_ = false;
    other.diagnostic_.reset();
  }
  return *this;
}

CompileResult::~CompileResult() = default;

bool CompileResult::Succeeded() const noexcept {
  return succeeded_ && compiled_.HasValue() && !diagnostic_.has_value();
}

const CompiledProtocol* CompileResult::Compiled() const noexcept {
  return Succeeded() ? &compiled_ : nullptr;
}

const CompileDiagnostic* CompileResult::Diagnostic() const noexcept {
  return diagnostic_.has_value() ? &*diagnostic_ : nullptr;
}

// 转移 owner 并使本结果不再成功；与内部 optional 型阶段结果的 Take 行为不可混为一谈。
CompiledProtocol CompileResult::TakeCompiled() && noexcept {
  succeeded_ = false;
  diagnostic_.reset();
  return std::move(compiled_);
}

// 【编译入口 01】JSON 与 YAML 前端归一后的 JSON 走相同的检查和预算。
// 只有 Plan 和描述一起成功时，才把唯一可用的编译结果交给调用者。
// 同步借用 JSON 输入。实际内部顺序是严格检查/结构 IR → 领域校验 → Plan 预算批准，
// 随后先构造 metadata → 组装 Budgeted Draft → 冻结 Plan → 核验 Plan/metadata → 完整产物。
// Plan-only 内部入口省略 metadata 阶段；本公开入口始终走带描述链路。
// 默认 metadata 上限按 DESKTOP 推导，此处不是按输入配置重新选择该默认值。
// 内部阶段异常会尝试转换为诊断；下面的诊断复制、facade/共享 state 分配仍可抛异常，
// 所以此函数与公开声明一样没有 noexcept，不承诺全链永不抛出。
CompileResult CompileProtocolJson(std::string_view json_bytes, const CompileOptions& options) {
  const std::size_t metadata_limit =
      options.metadata_memory_limit_bytes == kUseDefaultMetadataMemoryLimit
          ? internal::DerivedProtocolMetadataMemoryLimit(plan::ResourceProfile::DESKTOP)
          : options.metadata_memory_limit_bytes;
  internal::CompileProtocolArtifactsResult result =
      internal::CompileJsonToPlanWithMetadata(json_bytes, metadata_limit);
  if (!result.Succeeded()) {
    const internal::CompileDiagnostic* diagnostic = result.Diagnostic();
    if (diagnostic == nullptr) {
      CompileDiagnostic missing;
      missing.detail = "internal compiler failure has no diagnostic";
      return CompileResult(std::move(missing));
    }
    return CompileResult{MapDiagnostic(*diagnostic)};
  }
  // 仅在成功分支一次性提取；由 Impl/CompiledState 接管，不保留内部结果或原 JSON 的借用。
  auto artifacts = std::move(result).TakeArtifacts();
  auto impl = std::make_unique<CompiledProtocol::Impl>(std::move(artifacts));
  CompiledProtocol compiled(std::move(impl));
  return CompileResult(std::move(compiled));
}

}  // namespace pae
