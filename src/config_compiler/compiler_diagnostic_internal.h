#pragma once

#include "config_compiler.h"

namespace pae::config_compiler::compiler_internal {

bool SetDiagnostic(CompileDiagnostic& diagnostic, CompileStage stage, CompileError code,
                   std::string json_pointer, std::string detail,
                   std::optional<std::size_t> byte_offset = std::nullopt);
void AppendJsonPointerToken(std::string_view token, std::string& pointer);
std::string ChildPointer(std::string_view parent, std::string_view token);
std::string IndexPointer(std::string_view parent, std::size_t index);

}  // namespace pae::config_compiler::compiler_internal
