#include "pae/protocol_loader.h"

#include <array>
#include <fstream>
#include <utility>

namespace pae {
namespace {

// 与严格 JSON 编译入口的既有拒绝边界相同；YAML 上限直接取自其公开 Profile。
constexpr std::size_t kJsonInputBytes = 4U * 1024U * 1024U;

Diagnostic Make(std::string_view stage, std::string_view code, std::string_view description) {
  Diagnostic diagnostic;
  diagnostic.stage = stage;
  diagnostic.code = code;
  diagnostic.description = description;
  return diagnostic;
}

Diagnostic ConversionIssue(yaml::ConversionStatus status) {
  constexpr auto stage = "convert";
  switch (status) {
    case yaml::ConversionStatus::OK:
      return Make(stage, "OK", "转换成功");
    case yaml::ConversionStatus::INPUT_LIMIT:
      return Make(stage, "INPUT_LIMIT", "YAML 输入超过容量");
    case yaml::ConversionStatus::PARSER_BUDGET:
      return Make(stage, "PARSER_BUDGET", "YAML 解析资源超限");
    case yaml::ConversionStatus::AUXILIARY_BUDGET:
      return Make(stage, "AUXILIARY_BUDGET", "YAML 辅助存储超限");
    case yaml::ConversionStatus::OUTPUT_LIMIT:
      return Make(stage, "OUTPUT_LIMIT", "转换后的 JSON 超出容量");
    case yaml::ConversionStatus::ALLOCATION_FAILED:
      return Make(stage, "ALLOCATION_FAILED", "YAML 转换内存不足");
    case yaml::ConversionStatus::INVALID_YAML:
      return Make(stage, "INVALID_YAML", "YAML 语法不正确");
    case yaml::ConversionStatus::PROFILE_REJECTED:
      return Make(stage, "PROFILE_REJECTED", "配置不符合 PAE 受限 YAML 规则");
  }
  return Make(stage, "UNKNOWN", "未知 YAML 转换错误");
}

ProtocolLoadResult Fail(const Diagnostic& issue, std::string_view reason = {}) {
  ProtocolLoadResult result;
  auto& failure = result.failure.emplace();
  failure.diagnostic = issue;
  failure.detail = reason;
  return result;
}

ProtocolLoadResult Compile(std::string_view json, const CompileOptions& options,
                           const yaml::ConversionResult* source) {
  // 【编译 01】唯一语义入口：写 YAML 只改变编写体验，不另建一套协议解释器。
  auto compiled = CompileProtocolJson(json, options);
  if (compiled.Succeeded()) {
    ProtocolLoadResult result;
    result.protocol = std::move(compiled).TakeCompiled();
    return result;
  }
  const auto* error = compiled.Diagnostic();
  if (error == nullptr) {
    return Fail(Make("compile", "UNKNOWN", "未收到编译器的详细诊断"));
  }

  // 保留原始 JSON Pointer 与预算；YAML 映射只在 source 存活时查询，复制结果。
  auto result = Fail(DescribeFailure(*error), error->detail);
  result.failure->compiler = *error;
  if (source != nullptr) {
    result.failure->yaml_location = source->FindNearestSource(error->json_pointer);
  }
  return result;
}

}  // namespace

ProtocolLoadResult LoadProtocolText(std::string_view bytes, const ProtocolLoadOptions& options) {
  switch (options.format) {
    case ConfigFormat::JSON:
      return Compile(bytes, options.compile, nullptr);
    case ConfigFormat::YAML: {
      auto converted = yaml::ConvertToStrictJson(bytes);
      if (!converted.Succeeded()) {
        return Fail(ConversionIssue(converted.Status()), converted.Reason());
      }
      return Compile(converted.Json(), options.compile, &converted);
    }
  }
  return Fail(Make("read", "UNSUPPORTED_FORMAT", "请选择 YAML 或严格 JSON"));
}

ProtocolLoadResult LoadProtocolFile(const std::filesystem::path& path,
                                    const ProtocolLoadOptions& options) {
  if (options.format != ConfigFormat::JSON && options.format != ConfigFormat::YAML) {
    return Fail(Make("read", "UNSUPPORTED_FORMAT", "请选择 YAML 或严格 JSON"));
  }
  std::error_code file_error;
  if (!std::filesystem::is_regular_file(path, file_error)) {
    return Fail(Make("read", "NOT_REGULAR_FILE", "找不到可读取的普通配置文件"));
  }
  std::ifstream stream(path, std::ios::binary);
  if (!stream) return Fail(Make("read", "OPEN_FAILED", "无法打开配置文件"));

  // 【配置 03】按实际读到的字节限制内存。多探测一个字节，防止恰好截出合法前缀。
  const auto limit = options.format == ConfigFormat::YAML
                         ? yaml::TrialResourceLimitsV01().input_bytes
                         : kJsonInputBytes;
  std::array<char, 8192U> block;
  std::string bytes;
  for (;;) {
    const std::size_t remaining = limit - bytes.size();
    const auto amount = remaining < block.size() ? remaining + 1U : block.size();
    stream.read(block.data(), static_cast<std::streamsize>(amount));
    const auto count = static_cast<std::size_t>(stream.gcount());
    if (count > remaining) {
      return Fail(Make("read", "FILE_TOO_LARGE", "配置文件超过对应格式的输入容量"));
    }
    if (stream.bad() || (stream.fail() && !stream.eof())) {
      return Fail(Make("read", "READ_FAILED", "读取配置文件失败"));
    }
    bytes.append(block.data(), count);
    if (stream.eof()) break;
  }
  return LoadProtocolText(bytes, options);
}

}  // namespace pae
