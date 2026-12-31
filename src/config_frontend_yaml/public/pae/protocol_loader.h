#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#include "pae/diagnostic.h"
#include "pae/yaml_frontend.h"

namespace pae {

// 【配置 01】由调用方明确选择输入格式。不根据后缀猜测，也不在失败后切换解析器。
// 该便捷入口属于可选的 PAE::yaml_frontend；纯 JSON 工程只需 CompileProtocolJson。
enum class ConfigFormat { YAML, JSON };

struct ProtocolLoadOptions {
  ConfigFormat format = ConfigFormat::YAML;
  CompileOptions compile;
};

struct ProtocolLoadFailure {
  Diagnostic diagnostic;
  std::string detail;  // 补充原始原因，逻辑分支应读取 diagnostic 的 stage 和 code。
  std::optional<CompileDiagnostic> compiler;
  // YAML 转换成功后，才可能把编译器的 JSON Pointer 对回原配置。
  // ancestor_fallback 和 *_approximate 表示近似位置，不应当作错误 token 的精确坐标。
  std::optional<yaml::SourceLocation> yaml_location;
};

struct ProtocolLoadResult {
  CompiledProtocol protocol;
  std::optional<ProtocolLoadFailure> failure;

  [[nodiscard]] bool Succeeded() const noexcept {
    return protocol.HasValue() && !failure.has_value();
  }
};

// 【配置 02】调用结束后不再借用输入。内存不足等标准库异常可按编译器原合同传播。
[[nodiscard]] ProtocolLoadResult LoadProtocolText(
    std::string_view bytes, const ProtocolLoadOptions& options = {});

// 读取本地普通文件；只读、不写回。按对应前端的字节上限读取，超出即拒绝。
[[nodiscard]] ProtocolLoadResult LoadProtocolFile(
    const std::filesystem::path& path, const ProtocolLoadOptions& options = {});

}  // namespace pae
