#pragma once

#include "config_compiler.h"

namespace pae::config_compiler::compiler_internal {

bool AddSizeChecked(std::size_t value, std::size_t& total) noexcept;
void SetPlanMemoryDiagnostic(CompileDiagnostic& diagnostic, std::size_t required_bytes,
                             std::size_t limit_bytes, ResourceProfile profile);

}  // namespace pae::config_compiler::compiler_internal
