#include "compiler_diagnostic_internal.h"
#include <utility>

namespace pae::config_compiler::compiler_internal {

bool SetDiagnostic(CompileDiagnostic& diagnostic, CompileStage stage, CompileError code,
                   std::string json_pointer, std::string detail,
                   std::optional<std::size_t> byte_offset) {
  diagnostic =
      CompileDiagnostic{stage, code, std::move(json_pointer), byte_offset, std::move(detail)};
  return false;
}

void AppendJsonPointerToken(std::string_view token, std::string& pointer) {
  pointer.push_back('/');
  for (const char character : token) {
    if (character == '~') {
      pointer.append("~0");
    } else if (character == '/') {
      pointer.append("~1");
    } else {
      pointer.push_back(character);
    }
  }
}

std::string ChildPointer(std::string_view parent, std::string_view token) {
  std::string pointer{parent};
  AppendJsonPointerToken(token, pointer);
  return pointer;
}

std::string IndexPointer(std::string_view parent, std::size_t index) {
  return ChildPointer(parent, std::to_string(index));
}

}  // namespace pae::config_compiler::compiler_internal
