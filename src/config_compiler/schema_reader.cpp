#include "schema_reader_internal.h"
#include "compiler_diagnostic_internal.h"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <utility>

namespace pae::config_compiler::compiler_internal {

static bool IsContinuationByte(std::uint8_t byte) noexcept { return (byte & 0xC0U) == 0x80U; }

bool ValidateUtf8(std::string_view input, std::size_t& error_offset) noexcept {
  const auto* bytes = reinterpret_cast<const std::uint8_t*>(input.data());
  std::size_t index = 0U;
  while (index < input.size()) {
    const std::uint8_t first = bytes[index];
    if (first <= 0x7FU) {
      ++index;
      continue;
    }

    std::size_t sequence_length = 0U;
    std::uint32_t code_point = 0U;
    std::uint32_t minimum = 0U;
    if (first >= 0xC2U && first <= 0xDFU) {
      sequence_length = 2U;
      code_point = first & 0x1FU;
      minimum = 0x80U;
    } else if (first >= 0xE0U && first <= 0xEFU) {
      sequence_length = 3U;
      code_point = first & 0x0FU;
      minimum = 0x800U;
    } else if (first >= 0xF0U && first <= 0xF4U) {
      sequence_length = 4U;
      code_point = first & 0x07U;
      minimum = 0x10000U;
    } else {
      error_offset = index;
      return false;
    }

    if (sequence_length > input.size() - index) {
      error_offset = index;
      return false;
    }
    for (std::size_t continuation_index = 1U; continuation_index < sequence_length;
         ++continuation_index) {
      const std::uint8_t continuation = bytes[index + continuation_index];
      if (!IsContinuationByte(continuation)) {
        error_offset = index + continuation_index;
        return false;
      }
      code_point = (code_point << 6U) | (continuation & 0x3FU);
    }
    if (code_point < minimum || code_point > 0x10FFFFU ||
        (code_point >= 0xD800U && code_point <= 0xDFFFU)) {
      error_offset = index;
      return false;
    }
    index += sequence_length;
  }
  return true;
}

static std::size_t CountUtf8ScalarValues(std::string_view input) noexcept {
  return static_cast<std::size_t>(
      std::count_if(input.begin(), input.end(), [](const char character) {
        return !IsContinuationByte(static_cast<std::uint8_t>(character));
      }));
}

static bool IsAllowedProperty(std::string_view property,
                              std::initializer_list<std::string_view> allowed) noexcept {
  return std::find(allowed.begin(), allowed.end(), property) != allowed.end();
}

// 属性白名单属于结构门禁；多个未知属性取字典序最小者，不依赖对象成员书写顺序。
bool ValidateObjectProperties(yyjson_val* object, std::string_view pointer,
                              std::initializer_list<std::string_view> allowed,
                              CompileDiagnostic& diagnostic) {
  std::optional<std::string> first_unknown;
  yyjson_obj_iter iterator;
  yyjson_obj_iter_init(object, &iterator);
  while (yyjson_val* key = yyjson_obj_iter_next(&iterator)) {
    const std::string_view key_view{yyjson_get_str(key), yyjson_get_len(key)};
    if (!IsAllowedProperty(key_view, allowed) &&
        (!first_unknown.has_value() || key_view < std::string_view{*first_unknown})) {
      first_unknown = std::string{key_view};
    }
  }
  if (first_unknown.has_value()) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::UNKNOWN_PROPERTY,
                         ChildPointer(pointer, *first_unknown),
                         "unknown property is not allowed by the V0.1 draft slice");
  }
  return true;
}

yyjson_val* RequiredProperty(yyjson_val* object, std::string_view key, std::string_view pointer,
                             CompileDiagnostic& diagnostic) {
  yyjson_val* value = yyjson_obj_getn(object, key.data(), key.size());
  if (value == nullptr) {
    SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::MISSING_PROPERTY,
                  ChildPointer(pointer, key), "required property is missing");
  }
  return value;
}

// DOM 字符串只在此借用；按 Unicode 标量限制长度后复制到自有 IR，保留显式字节长度。
bool ReadString(yyjson_val* value, std::string_view pointer, std::size_t min_length,
                std::size_t max_length, std::string& output, CompileDiagnostic& diagnostic) {
  if (!yyjson_is_str(value)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         std::string(pointer), "expected a JSON string");
  }
  const std::string_view decoded{yyjson_get_str(value), yyjson_get_len(value)};
  std::size_t invalid_offset = 0U;
  if (!ValidateUtf8(decoded, invalid_offset)) {
    return SetDiagnostic(diagnostic, CompileStage::INTERNAL,
                         CompileError::INTERNAL_CONTRACT_VIOLATION, std::string(pointer),
                         "yyjson returned a decoded string that is not valid UTF-8");
  }
  const std::size_t scalar_count = CountUtf8ScalarValues(decoded);
  if (scalar_count < min_length || scalar_count > max_length) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::INVALID_STRING_LENGTH,
                         std::string(pointer),
                         "decoded Unicode scalar count is outside the draft Schema range");
  }
  output.assign(decoded.data(), decoded.size());
  return true;
}

static bool IsStableId(std::string_view value) noexcept {
  if (value.empty() || value.front() < 'a' || value.front() > 'z') {
    return false;
  }
  return std::all_of(value.begin() + 1, value.end(), [](char character) {
    return (character >= 'a' && character <= 'z') || (character >= '0' && character <= '9') ||
           character == '_';
  });
}

bool ReadStableId(yyjson_val* value, std::string_view pointer, std::string& output,
                  CompileDiagnostic& diagnostic) {
  if (!ReadString(value, pointer, 1U, 128U, output, diagnostic)) {
    return false;
  }
  if (!IsStableId(output)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::INVALID_ID,
                         std::string(pointer), "stable ID must match ^[a-z][a-z0-9_]*$");
  }
  return true;
}

// 只接受精确非负整数 Token，连 unsigned -0 也拒绝；逐位累加前检查溢出。
bool ReadExactUint64(yyjson_val* value, std::string_view pointer, std::uint64_t& output,
                     CompileDiagnostic& diagnostic) {
  if (!yyjson_is_raw(value)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         std::string(pointer), "expected an unsigned integer JSON token");
  }
  const std::string_view token{yyjson_get_raw(value), yyjson_get_len(value)};
  if (token.empty()) {
    return SetDiagnostic(diagnostic, CompileStage::INTERNAL,
                         CompileError::INTERNAL_CONTRACT_VIOLATION, std::string(pointer),
                         "yyjson returned an empty raw number token");
  }
  if (token.front() == '-') {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::INTEGER_OUT_OF_RANGE,
                         std::string(pointer),
                         "negative token is not valid for an unsigned property");
  }
  if (!std::all_of(token.begin(), token.end(),
                   [](char character) { return character >= '0' && character <= '9'; })) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::INTEGER_NOT_EXACT,
                         std::string(pointer),
                         "fraction and exponent forms are not accepted for integer properties");
  }

  std::uint64_t parsed = 0U;
  for (const char character : token) {
    const std::uint64_t digit = static_cast<std::uint64_t>(character - '0');
    if (parsed > (std::numeric_limits<std::uint64_t>::max() - digit) / 10U) {
      return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::INTEGER_OUT_OF_RANGE,
                           std::string(pointer), "unsigned integer token exceeds UINT64_MAX");
    }
    parsed = parsed * 10U + digit;
  }
  output = parsed;
  return true;
}

// 先以无符号幅值解析，单独处理 INT64_MIN；signed -0 归一为 0，不做越界有符号取反。
bool ReadExactInt64(yyjson_val* value, std::string_view pointer, std::int64_t& output,
                    CompileDiagnostic& diagnostic) {
  if (!yyjson_is_raw(value)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         std::string(pointer), "expected a signed integer JSON token");
  }
  const std::string_view token{yyjson_get_raw(value), yyjson_get_len(value)};
  if (token.empty()) {
    return SetDiagnostic(diagnostic, CompileStage::INTERNAL,
                         CompileError::INTERNAL_CONTRACT_VIOLATION, std::string(pointer),
                         "yyjson returned an empty raw number token");
  }
  const bool negative = token.front() == '-';
  const std::string_view digits = negative ? token.substr(1U) : token;
  if (digits.empty() || !std::all_of(digits.begin(), digits.end(), [](char character) {
        return character >= '0' && character <= '9';
      })) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::INTEGER_NOT_EXACT,
                         std::string(pointer),
                         "fraction and exponent forms are not accepted for integer properties");
  }
  const std::uint64_t limit =
      negative ? std::uint64_t{1U} << 63U
               : static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)());
  std::uint64_t magnitude = 0U;
  for (const char character : digits) {
    const std::uint64_t digit = static_cast<std::uint64_t>(character - '0');
    if (magnitude > (limit - digit) / 10U) {
      return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::INTEGER_OUT_OF_RANGE,
                           std::string(pointer), "signed integer token is outside INT64 range");
    }
    magnitude = magnitude * 10U + digit;
  }
  if (!negative || magnitude == 0U) {
    output = static_cast<std::int64_t>(magnitude);
  } else if (magnitude == (std::uint64_t{1U} << 63U)) {
    output = (std::numeric_limits<std::int64_t>::min)();
  } else {
    output = -static_cast<std::int64_t>(magnitude);
  }
  return true;
}

bool ReadRequiredString(yyjson_val* object, std::string_view key, std::string_view pointer,
                        std::size_t min_length, std::size_t max_length, std::string& output,
                        CompileDiagnostic& diagnostic) {
  yyjson_val* value = RequiredProperty(object, key, pointer, diagnostic);
  return value != nullptr &&
         ReadString(value, ChildPointer(pointer, key), min_length, max_length, output, diagnostic);
}

bool ReadRequiredId(yyjson_val* object, std::string_view key, std::string_view pointer,
                    std::string& output, CompileDiagnostic& diagnostic) {
  yyjson_val* value = RequiredProperty(object, key, pointer, diagnostic);
  return value != nullptr && ReadStableId(value, ChildPointer(pointer, key), output, diagnostic);
}

bool ReadRequiredUint64(yyjson_val* object, std::string_view key, std::string_view pointer,
                        std::uint64_t& output, CompileDiagnostic& diagnostic) {
  yyjson_val* value = RequiredProperty(object, key, pointer, diagnostic);
  return value != nullptr && ReadExactUint64(value, ChildPointer(pointer, key), output, diagnostic);
}

bool ReadRequiredBool(yyjson_val* object, std::string_view key, std::string_view pointer,
                      bool& output, CompileDiagnostic& diagnostic) {
  yyjson_val* value = RequiredProperty(object, key, pointer, diagnostic);
  if (value == nullptr) {
    return false;
  }
  if (!yyjson_is_bool(value)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         ChildPointer(pointer, key), "expected a JSON boolean");
  }
  output = yyjson_get_bool(value);
  return true;
}

bool ReadRequiredCrcHex(yyjson_val* object, std::string_view key, std::string_view pointer,
                        std::size_t digits, std::uint32_t& output, CompileDiagnostic& diagnostic) {
  std::string token;
  if (!ReadRequiredString(object, key, pointer, digits, digits, token, diagnostic)) {
    return false;
  }
  std::uint32_t parsed = 0U;
  for (const char character : token) {
    std::uint32_t nibble = 0U;
    if (character >= '0' && character <= '9') {
      nibble = static_cast<std::uint32_t>(character - '0');
    } else if (character >= 'A' && character <= 'F') {
      nibble = static_cast<std::uint32_t>(character - 'A' + 10);
    } else {
      return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::INVALID_ENUM_VALUE,
                           ChildPointer(pointer, key),
                           "CRC hexadecimal value must use fixed-width uppercase hexadecimal");
    }
    parsed = static_cast<std::uint32_t>((parsed << 4U) | nibble);
  }
  output = parsed;
  return true;
}

bool ParseHexBytes(std::string_view input, std::vector<std::uint8_t>& output) {
  if (input.size() < 2U || (input.size() + 1U) % 3U != 0U) {
    return false;
  }
  output.clear();
  output.reserve((input.size() + 1U) / 3U);
  for (std::size_t index = 0U; index < input.size(); index += 3U) {
    const char high = input[index];
    const char low = input[index + 1U];
    const auto HexValue = [](char character) -> std::optional<std::uint8_t> {
      if (character >= '0' && character <= '9') {
        return static_cast<std::uint8_t>(character - '0');
      }
      if (character >= 'A' && character <= 'F') {
        return static_cast<std::uint8_t>(character - 'A' + 10);
      }
      return std::nullopt;
    };
    const auto high_value = HexValue(high);
    const auto low_value = HexValue(low);
    if (!high_value.has_value() || !low_value.has_value()) {
      return false;
    }
    output.push_back(static_cast<std::uint8_t>((*high_value << 4U) | *low_value));
    if (index + 2U < input.size() && input[index + 2U] != ' ') {
      return false;
    }
  }
  return true;
}

bool ReadEnumToken(yyjson_val* value, std::string_view pointer,
                   std::initializer_list<std::string_view> allowed, std::string& output,
                   CompileDiagnostic& diagnostic) {
  if (!ReadString(value, pointer, 1U, 64U, output, diagnostic)) {
    return false;
  }
  if (!IsAllowedProperty(output, allowed)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::INVALID_ENUM_VALUE,
                         std::string(pointer),
                         "string is not one of the allowed draft Schema enum values");
  }
  return true;
}

}  // namespace pae::config_compiler::compiler_internal
