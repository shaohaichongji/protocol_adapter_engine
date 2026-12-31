#pragma once

#include <yyjson.h>
#include <string_view>
#include "config_compiler.h"

namespace pae::config_compiler::compiler_internal {

bool ParseEncode(yyjson_val* value, std::string_view pointer, ValueType value_type,
                 bool supports_computed_length, EncodeIr& output, CompileDiagnostic& diagnostic);
bool ParseFields(yyjson_val* value, std::string_view pointer, bool supports_bitfields,
                 bool supports_int64, bool supports_conversion, bool supports_computed_length,
                 bool variable_layout, std::vector<FieldIr>& output,
                 CompileDiagnostic& diagnostic);
bool ParseBitContainers(yyjson_val* value, std::string_view pointer,
                        std::vector<BitContainerIr>& output, CompileDiagnostic& diagnostic);
bool ParseIntegrity(yyjson_val* value, std::string_view pointer, bool supports_crc,
                    bool variable_layout, IntegrityIr& output, CompileDiagnostic& diagnostic);
bool ParseBoundedPayloadLayout(yyjson_val* value, std::string_view pointer,
                               BoundedPayloadIr& output, CompileDiagnostic& diagnostic);
bool ParseTextMessage(yyjson_val* value, std::string_view pointer, MessageIr& output,
                      CompileDiagnostic& diagnostic);

}  // namespace pae::config_compiler::compiler_internal
