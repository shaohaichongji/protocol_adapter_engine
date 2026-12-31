#pragma once

#include <yyjson.h>
#include <string_view>
#include <initializer_list>
#include "config_compiler.h"

namespace pae::config_compiler::compiler_internal {

bool ValidateUtf8(std::string_view input, std::size_t& error_offset) noexcept;
bool ValidateObjectProperties(yyjson_val* object, std::string_view pointer,
                              std::initializer_list<std::string_view> allowed,
                              CompileDiagnostic& diagnostic);
yyjson_val* RequiredProperty(yyjson_val* object, std::string_view key, std::string_view pointer,
                             CompileDiagnostic& diagnostic);
bool ReadString(yyjson_val* value, std::string_view pointer, std::size_t min_length,
                std::size_t max_length, std::string& output, CompileDiagnostic& diagnostic);
bool ReadStableId(yyjson_val* value, std::string_view pointer, std::string& output,
                  CompileDiagnostic& diagnostic);
bool ReadExactUint64(yyjson_val* value, std::string_view pointer, std::uint64_t& output,
                     CompileDiagnostic& diagnostic);
bool ReadExactInt64(yyjson_val* value, std::string_view pointer, std::int64_t& output,
                    CompileDiagnostic& diagnostic);
bool ReadRequiredString(yyjson_val* object, std::string_view key, std::string_view pointer,
                        std::size_t min_length, std::size_t max_length, std::string& output,
                        CompileDiagnostic& diagnostic);
bool ReadRequiredId(yyjson_val* object, std::string_view key, std::string_view pointer,
                    std::string& output, CompileDiagnostic& diagnostic);
bool ReadRequiredUint64(yyjson_val* object, std::string_view key, std::string_view pointer,
                        std::uint64_t& output, CompileDiagnostic& diagnostic);
bool ReadRequiredBool(yyjson_val* object, std::string_view key, std::string_view pointer,
                      bool& output, CompileDiagnostic& diagnostic);
bool ReadRequiredCrcHex(yyjson_val* object, std::string_view key, std::string_view pointer,
                        std::size_t digits, std::uint32_t& output, CompileDiagnostic& diagnostic);
bool ParseHexBytes(std::string_view input, std::vector<std::uint8_t>& output);
bool ReadEnumToken(yyjson_val* value, std::string_view pointer,
                   std::initializer_list<std::string_view> allowed, std::string& output,
                   CompileDiagnostic& diagnostic);

}  // namespace pae::config_compiler::compiler_internal
