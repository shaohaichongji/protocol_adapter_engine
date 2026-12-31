#pragma once

#include <yyjson.h>
#include <string_view>
#include "config_compiler.h"

namespace pae::config_compiler::compiler_internal {

bool BuildSchemaIr(yyjson_val* root, SchemaIr& output, CompileDiagnostic& diagnostic);

}  // namespace pae::config_compiler::compiler_internal
