#include "schema_reader_internal.h"
#include "message_parser_internal.h"
#include "compiler_diagnostic_internal.h"
#include <utility>

namespace pae::config_compiler::compiler_internal {

namespace {

bool ParseUnsignedWire(yyjson_val* value, std::string_view pointer, WireIr& output,
                       CompileDiagnostic& diagnostic) {
  if (!yyjson_is_obj(value)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         std::string(pointer), "wire must be an object");
  }
  if (!ValidateObjectProperties(value, pointer,
                                {"codec", "byte_offset", "byte_width", "byte_order"}, diagnostic)) {
    return false;
  }
  yyjson_val* codec = RequiredProperty(value, "codec", pointer, diagnostic);
  std::string codec_token;
  if (codec == nullptr ||
      !ReadEnumToken(codec, ChildPointer(pointer, "codec"), {"unsigned_integer"}, codec_token,
                     diagnostic) ||
      !ReadRequiredUint64(value, "byte_offset", pointer, output.byte_offset, diagnostic) ||
      !ReadRequiredUint64(value, "byte_width", pointer, output.byte_width, diagnostic)) {
    return false;
  }
  if (output.byte_offset >= 1024U * 1024U || output.byte_width == 0U || output.byte_width > 8U) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::INTEGER_OUT_OF_RANGE,
                         output.byte_width == 0U || output.byte_width > 8U
                             ? ChildPointer(pointer, "byte_width")
                             : ChildPointer(pointer, "byte_offset"),
                         "unsigned integer wire offset or width is outside the draft Schema range");
  }

  yyjson_val* byte_order = yyjson_obj_get(value, "byte_order");
  if (output.byte_width > 1U && byte_order == nullptr) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::MISSING_PROPERTY,
                         ChildPointer(pointer, "byte_order"),
                         "multi-byte integer requires an explicit byte order");
  }
  if (byte_order != nullptr) {
    std::string byte_order_token;
    if (!ReadEnumToken(byte_order, ChildPointer(pointer, "byte_order"),
                       {"big_endian", "little_endian"}, byte_order_token, diagnostic)) {
      return false;
    }
    output.byte_order = byte_order_token == "big_endian" ? ByteOrder::BIG : ByteOrder::LITTLE;
  } else {
    output.byte_order = ByteOrder::NOT_APPLICABLE;
  }
  output.codec = WireCodec::UNSIGNED_INTEGER;
  output.origin.json_pointer = std::string{pointer};
  return true;
}

bool ParseBytesWire(yyjson_val* value, std::string_view pointer, bool allow_omitted_length,
                    WireIr& output, CompileDiagnostic& diagnostic) {
  if (!yyjson_is_obj(value)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         std::string(pointer), "wire must be an object");
  }
  if (!ValidateObjectProperties(value, pointer, {"codec", "byte_offset", "byte_length"},
                                diagnostic)) {
    return false;
  }
  yyjson_val* codec = RequiredProperty(value, "codec", pointer, diagnostic);
  std::string codec_token;
  if (codec == nullptr ||
      !ReadEnumToken(codec, ChildPointer(pointer, "codec"), {"bytes"}, codec_token, diagnostic) ||
      !ReadRequiredUint64(value, "byte_offset", pointer, output.byte_offset, diagnostic)) {
    return false;
  }
  yyjson_val* byte_length = yyjson_obj_get(value, "byte_length");
  if (byte_length == nullptr) {
    if (!allow_omitted_length) {
      return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::MISSING_PROPERTY,
                           ChildPointer(pointer, "byte_length"),
                           "fixed BYTES wire requires byte_length");
    }
    output.byte_width = 0U;
  } else if (!ReadExactUint64(byte_length, ChildPointer(pointer, "byte_length"), output.byte_width,
                              diagnostic)) {
    return false;
  }
  if (output.byte_offset >= 1024U * 1024U || (!allow_omitted_length && output.byte_width == 0U) ||
      output.byte_width > 1024U * 1024U) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::INTEGER_OUT_OF_RANGE,
                         output.byte_width == 0U || output.byte_width > 1024U * 1024U
                             ? ChildPointer(pointer, "byte_length")
                             : ChildPointer(pointer, "byte_offset"),
                         "byte wire offset or length is outside the draft Schema range");
  }
  output.codec = WireCodec::BYTES;
  output.byte_order = ByteOrder::NOT_APPLICABLE;
  output.origin.json_pointer = std::string{pointer};
  return true;
}

bool ParseBitfieldWire(yyjson_val* value, std::string_view pointer, WireIr& output,
                       CompileDiagnostic& diagnostic) {
  if (!yyjson_is_obj(value)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         std::string(pointer), "wire must be an object");
  }
  if (!ValidateObjectProperties(value, pointer,
                                {"codec", "container_id", "bit_offset", "bit_width"}, diagnostic)) {
    return false;
  }
  yyjson_val* codec = RequiredProperty(value, "codec", pointer, diagnostic);
  std::string codec_token;
  if (codec == nullptr ||
      !ReadEnumToken(codec, ChildPointer(pointer, "codec"), {"bitfield"}, codec_token,
                     diagnostic) ||
      !ReadRequiredId(value, "container_id", pointer, output.container_id, diagnostic) ||
      !ReadRequiredUint64(value, "bit_offset", pointer, output.bit_offset, diagnostic) ||
      !ReadRequiredUint64(value, "bit_width", pointer, output.bit_width, diagnostic)) {
    return false;
  }
  if (output.bit_offset >= 64U || output.bit_width == 0U || output.bit_width > 64U) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::INTEGER_OUT_OF_RANGE,
                         output.bit_width == 0U || output.bit_width > 64U
                             ? ChildPointer(pointer, "bit_width")
                             : ChildPointer(pointer, "bit_offset"),
                         "bitfield offset and width must be within a 64-bit container");
  }
  output.codec = WireCodec::BITFIELD;
  output.origin.json_pointer = std::string{pointer};
  return true;
}

// 单字节必须省略 byte_order，以 NOT_APPLICABLE 表示；多字节必须显式声明有效字节序。
bool ParseBitContainer(yyjson_val* value, std::string_view pointer, BitContainerIr& output,
                       CompileDiagnostic& diagnostic) {
  if (!yyjson_is_obj(value)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         std::string(pointer), "bit container must be an object");
  }
  if (!ValidateObjectProperties(value, pointer,
                                {"id", "container_offset", "container_width", "byte_order",
                                 "bit_numbering", "base_value"},
                                diagnostic) ||
      !ReadRequiredId(value, "id", pointer, output.id, diagnostic) ||
      !ReadRequiredUint64(value, "container_offset", pointer, output.byte_offset, diagnostic) ||
      !ReadRequiredUint64(value, "container_width", pointer, output.byte_width, diagnostic) ||
      !ReadRequiredUint64(value, "base_value", pointer, output.base_value, diagnostic)) {
    return false;
  }
  if (output.byte_width != 1U && output.byte_width != 2U && output.byte_width != 4U &&
      output.byte_width != 8U) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::INVALID_ENUM_VALUE,
                         ChildPointer(pointer, "container_width"),
                         "bit container width must be 1, 2, 4, or 8 bytes");
  }
  yyjson_val* order = yyjson_obj_get(value, "byte_order");
  if (output.byte_width > 1U && order == nullptr) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::MISSING_PROPERTY,
                         ChildPointer(pointer, "byte_order"),
                         "multi-byte bit container requires an explicit byte order");
  }
  if (output.byte_width == 1U && order != nullptr) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::UNKNOWN_PROPERTY,
                         ChildPointer(pointer, "byte_order"),
                         "single-byte bit container must omit byte_order");
  }
  if (order != nullptr) {
    std::string token;
    if (!ReadEnumToken(order, ChildPointer(pointer, "byte_order"), {"big_endian", "little_endian"},
                       token, diagnostic)) {
      return false;
    }
    output.byte_order = token == "big_endian" ? ByteOrder::BIG : ByteOrder::LITTLE;
  }
  yyjson_val* numbering = RequiredProperty(value, "bit_numbering", pointer, diagnostic);
  std::string token;
  if (numbering == nullptr || !ReadEnumToken(numbering, ChildPointer(pointer, "bit_numbering"),
                                             {"lsb0", "msb0"}, token, diagnostic)) {
    return false;
  }
  output.bit_numbering = token == "lsb0" ? BitNumbering::LSB0 : BitNumbering::MSB0;
  output.origin.json_pointer = std::string{pointer};
  return true;
}

}  // namespace

bool ParseEncode(yyjson_val* value, std::string_view pointer, ValueType value_type,
                 bool supports_computed_length, EncodeIr& output, CompileDiagnostic& diagnostic) {
  if (!yyjson_is_obj(value)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         std::string(pointer), "encode must be an object");
  }
  yyjson_val* source = RequiredProperty(value, "source", pointer, diagnostic);
  std::string source_token;
  if (source == nullptr ||
      !ReadString(source, ChildPointer(pointer, "source"), 1U, 32U, source_token, diagnostic)) {
    return false;
  }
  if (source_token == "computed") {
    if (supports_computed_length && value_type == ValueType::UINT64) {
      if (!ValidateObjectProperties(value, pointer, {"source"}, diagnostic)) return false;
      output.source = EncodeSource::COMPUTED;
      output.origin.json_pointer = std::string{pointer};
      return true;
    }
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::UNSUPPORTED_FEATURE,
                         ChildPointer(pointer, "source"),
                         "computed length requires a Schema 0.7 UINT64 field");
  }
  if (source_token == "input") {
    if (!ValidateObjectProperties(value, pointer, {"source"}, diagnostic)) {
      return false;
    }
    output.source = EncodeSource::INPUT;
    output.origin.json_pointer = std::string{pointer};
    return true;
  }
  if (source_token != "constant") {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::INVALID_ENUM_VALUE,
                         ChildPointer(pointer, "source"),
                         "encode source must be input or constant in this draft slice");
  }
  if (value_type != ValueType::UINT64 && value_type != ValueType::INT64) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::UNSUPPORTED_FEATURE,
                         ChildPointer(pointer, "source"),
                         "constant encode source is supported only for UINT64 and INT64");
  }
  if (!ValidateObjectProperties(value, pointer, {"source", "value"}, diagnostic)) {
    return false;
  }
  output.source = EncodeSource::CONSTANT;
  yyjson_val* constant = RequiredProperty(value, "value", pointer, diagnostic);
  if (constant == nullptr) {
    return false;
  }
  if (value_type == ValueType::INT64) {
    std::int64_t parsed = 0;
    if (!ReadExactInt64(constant, ChildPointer(pointer, "value"), parsed, diagnostic)) {
      return false;
    }
    output.signed_constant_value = parsed;
  } else {
    std::uint64_t parsed = 0U;
    if (!ReadExactUint64(constant, ChildPointer(pointer, "value"), parsed, diagnostic)) {
      return false;
    }
    output.constant_value = parsed;
  }
  output.origin.json_pointer = std::string{pointer};
  return true;
}

namespace {

bool ParseComputedLength(yyjson_val* value, std::string_view pointer, bool supports_payload_scope,
                         ComputedLengthIr& output, CompileDiagnostic& diagnostic) {
  if (!yyjson_is_obj(value)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         std::string{pointer}, "computed length must be an object");
  }
  yyjson_val* kind = RequiredProperty(value, "kind", pointer, diagnostic);
  yyjson_val* scope = RequiredProperty(value, "scope", pointer, diagnostic);
  std::string kind_token;
  std::string scope_token;
  if (kind == nullptr || scope == nullptr ||
      !ReadEnumToken(kind, ChildPointer(pointer, "kind"), {"length"}, kind_token, diagnostic) ||
      !ReadEnumToken(scope, ChildPointer(pointer, "scope"),
                     supports_payload_scope
                         ? std::initializer_list<std::string_view>{"frame", "region", "payload"}
                         : std::initializer_list<std::string_view>{"frame", "region"},
                     scope_token, diagnostic)) {
    return false;
  }
  output.origin.json_pointer = std::string{pointer};
  if (scope_token == "frame") {
    if (!ValidateObjectProperties(value, pointer, {"kind", "scope"}, diagnostic)) return false;
    output.scope = ComputedLengthScope::FRAME;
    return true;
  }
  if (scope_token == "payload") {
    if (!ValidateObjectProperties(value, pointer, {"kind", "scope"}, diagnostic)) return false;
    output.scope = ComputedLengthScope::PAYLOAD;
    return true;
  }
  if (!ValidateObjectProperties(value, pointer, {"kind", "scope", "range"}, diagnostic))
    return false;
  yyjson_val* range = RequiredProperty(value, "range", pointer, diagnostic);
  const std::string range_pointer = ChildPointer(pointer, "range");
  if (range == nullptr || !yyjson_is_obj(range)) {
    if (range != nullptr) {
      return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                           range_pointer, "computed length range must be an object");
    }
    return false;
  }
  if (!ValidateObjectProperties(range, range_pointer, {"byte_offset", "byte_length"}, diagnostic) ||
      !ReadRequiredUint64(range, "byte_offset", range_pointer, output.range_offset, diagnostic) ||
      !ReadRequiredUint64(range, "byte_length", range_pointer, output.range_length, diagnostic)) {
    return false;
  }
  output.scope = ComputedLengthScope::REGION;
  output.range_origin.json_pointer = range_pointer;
  return true;
}

bool ParseEnumEntries(yyjson_val* value, std::string_view pointer, std::vector<EnumEntryIr>& output,
                      CompileDiagnostic& diagnostic) {
  if (!yyjson_is_arr(value)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         std::string(pointer), "enum_entries must be an array");
  }
  if (yyjson_arr_size(value) == 0U) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::EMPTY_ARRAY,
                         std::string(pointer), "enum_entries must not be empty");
  }
  output.clear();
  output.reserve(yyjson_arr_size(value));
  yyjson_arr_iter iterator;
  yyjson_arr_iter_init(value, &iterator);
  std::size_t index = 0U;
  while (yyjson_val* entry_value = yyjson_arr_iter_next(&iterator)) {
    const std::string entry_pointer = IndexPointer(pointer, index);
    if (!yyjson_is_obj(entry_value)) {
      return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                           entry_pointer, "enum entry must be an object");
    }
    if (!ValidateObjectProperties(entry_value, entry_pointer, {"id", "display_name", "raw_value"},
                                  diagnostic)) {
      return false;
    }
    EnumEntryIr entry;
    if (!ReadRequiredId(entry_value, "id", entry_pointer, entry.id, diagnostic) ||
        !ReadRequiredString(entry_value, "display_name", entry_pointer, 1U, 256U,
                            entry.display_name, diagnostic) ||
        !ReadRequiredUint64(entry_value, "raw_value", entry_pointer, entry.raw_value, diagnostic)) {
      return false;
    }
    entry.origin.json_pointer = entry_pointer;
    output.push_back(std::move(entry));
    ++index;
  }
  return true;
}

bool ParseRational(yyjson_val* value, std::string_view pointer, RationalIr& output,
                   CompileDiagnostic& diagnostic) {
  if (!yyjson_is_obj(value)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         std::string(pointer), "rational parameter must be an object");
  }
  if (!ValidateObjectProperties(value, pointer, {"numerator", "denominator"}, diagnostic)) {
    return false;
  }
  yyjson_val* numerator = RequiredProperty(value, "numerator", pointer, diagnostic);
  yyjson_val* denominator = RequiredProperty(value, "denominator", pointer, diagnostic);
  if (numerator == nullptr || denominator == nullptr ||
      !ReadExactInt64(numerator, ChildPointer(pointer, "numerator"), output.numerator,
                      diagnostic) ||
      !ReadExactUint64(denominator, ChildPointer(pointer, "denominator"), output.denominator,
                       diagnostic)) {
    return false;
  }
  if (output.denominator == 0U || output.denominator > 1000000000000000000ULL) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::INTEGER_OUT_OF_RANGE,
                         ChildPointer(pointer, "denominator"),
                         "denominator must be in the author range 1..1000000000000000000");
  }
  output.origin.json_pointer = std::string{pointer};
  return true;
}

bool ParseConversion(yyjson_val* value, std::string_view pointer, LinearConversionIr& output,
                     CompileDiagnostic& diagnostic) {
  if (!yyjson_is_obj(value)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         std::string(pointer), "conversion must be an object");
  }
  if (!ValidateObjectProperties(value, pointer, {"kind", "output_type", "scale", "bias"},
                                diagnostic)) {
    return false;
  }
  yyjson_val* kind = RequiredProperty(value, "kind", pointer, diagnostic);
  yyjson_val* output_type = RequiredProperty(value, "output_type", pointer, diagnostic);
  std::string kind_token;
  std::string output_token;
  if (kind == nullptr || output_type == nullptr ||
      !ReadEnumToken(kind, ChildPointer(pointer, "kind"), {"linear"}, kind_token, diagnostic) ||
      !ReadEnumToken(output_type, ChildPointer(pointer, "output_type"), {"DECIMAL64"}, output_token,
                     diagnostic)) {
    return false;
  }
  yyjson_val* scale = RequiredProperty(value, "scale", pointer, diagnostic);
  yyjson_val* bias = RequiredProperty(value, "bias", pointer, diagnostic);
  if (scale == nullptr || bias == nullptr ||
      !ParseRational(scale, ChildPointer(pointer, "scale"), output.scale, diagnostic) ||
      !ParseRational(bias, ChildPointer(pointer, "bias"), output.bias, diagnostic)) {
    return false;
  }
  output.origin.json_pointer = std::string{pointer};
  return true;
}

bool ParseField(yyjson_val* value, std::string_view pointer, bool supports_bitfields,
                bool supports_int64, bool supports_conversion, bool supports_computed_length,
                bool variable_layout, FieldIr& output, CompileDiagnostic& diagnostic) {
  if (!yyjson_is_obj(value)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         std::string(pointer), "field must be an object");
  }
  yyjson_val* value_type_value = RequiredProperty(value, "value_type", pointer, diagnostic);
  std::string value_type;
  if (value_type_value == nullptr ||
      !ReadEnumToken(
          value_type_value, ChildPointer(pointer, "value_type"),
          supports_int64
              ? std::initializer_list<std::string_view>{"UINT64", "INT64", "BYTES", "ENUM", "BOOL"}
          : supports_bitfields
              ? std::initializer_list<std::string_view>{"UINT64", "BYTES", "ENUM", "BOOL"}
              : std::initializer_list<std::string_view>{"UINT64", "BYTES", "ENUM"},
          value_type, diagnostic)) {
    return false;
  }
  if (value_type == "UINT64") {
    output.value_type = ValueType::UINT64;
    if (!ValidateObjectProperties(
            value, pointer,
            supports_computed_length
                ? std::initializer_list<std::string_view>{"id", "display_name", "description",
                                                          "source_ref", "value_type", "wire",
                                                          "encode", "computed", "conversion"}
            : supports_conversion
                ? std::initializer_list<std::string_view>{"id", "display_name", "description",
                                                          "source_ref", "value_type", "wire",
                                                          "encode", "conversion"}
                : std::initializer_list<std::string_view>{"id", "display_name", "description",
                                                          "source_ref", "value_type", "wire",
                                                          "encode"},
            diagnostic)) {
      return false;
    }
  } else if (value_type == "INT64") {
    output.value_type = ValueType::INT64;
    if (!ValidateObjectProperties(
            value, pointer,
            supports_conversion
                ? std::initializer_list<std::string_view>{"id", "display_name", "description",
                                                          "source_ref", "value_type", "wire",
                                                          "encode", "conversion"}
                : std::initializer_list<std::string_view>{"id", "display_name", "description",
                                                          "source_ref", "value_type", "wire",
                                                          "encode"},
            diagnostic)) {
      return false;
    }
  } else if (value_type == "BYTES") {
    output.value_type = ValueType::BYTES;
    if (!ValidateObjectProperties(
            value, pointer,
            {"id", "display_name", "description", "source_ref", "value_type", "wire", "encode"},
            diagnostic)) {
      return false;
    }
  } else if (value_type == "ENUM") {
    output.value_type = ValueType::ENUM;
    if (!ValidateObjectProperties(value, pointer,
                                  {"id", "display_name", "description", "source_ref", "value_type",
                                   "wire", "encode", "unknown_enum_policy", "enum_entries"},
                                  diagnostic)) {
      return false;
    }
  } else {
    output.value_type = ValueType::BOOL;
    if (!ValidateObjectProperties(
            value, pointer,
            {"id", "display_name", "description", "source_ref", "value_type", "wire", "encode"},
            diagnostic)) {
      return false;
    }
  }

  if (!ReadRequiredId(value, "id", pointer, output.id, diagnostic) ||
      !ReadRequiredString(value, "display_name", pointer, 1U, 256U, output.display_name,
                          diagnostic) ||
      !ReadRequiredString(value, "description", pointer, 0U, 1024U, output.description,
                          diagnostic) ||
      !ReadRequiredString(value, "source_ref", pointer, 1U, 512U, output.source_ref, diagnostic)) {
    return false;
  }

  yyjson_val* wire = RequiredProperty(value, "wire", pointer, diagnostic);
  if (wire == nullptr) {
    return false;
  }
  const std::string wire_pointer = ChildPointer(pointer, "wire");
  yyjson_val* codec_value = yyjson_obj_get(wire, "codec");
  const bool is_bitfield = codec_value != nullptr && yyjson_is_str(codec_value) &&
                           std::string_view{yyjson_get_str(codec_value)} == "bitfield";
  if (is_bitfield) {
    if (!supports_bitfields || output.value_type == ValueType::BYTES ||
        output.value_type == ValueType::INT64 ||
        !ParseBitfieldWire(wire, wire_pointer, output.wire, diagnostic)) {
      if (!supports_bitfields || output.value_type == ValueType::BYTES ||
          output.value_type == ValueType::INT64) {
        return SetDiagnostic(
            diagnostic, CompileStage::STRUCTURAL, CompileError::UNSUPPORTED_FEATURE, wire_pointer,
            "bitfield wire is available only for Schema 0.2 BOOL, UINT64, and ENUM fields");
      }
      return false;
    }
  } else if (output.value_type == ValueType::BOOL) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::UNSUPPORTED_FEATURE,
                         wire_pointer, "BOOL requires bitfield wire");
  } else if (output.value_type == ValueType::BYTES) {
    if (!ParseBytesWire(wire, wire_pointer, variable_layout, output.wire, diagnostic)) {
      return false;
    }
  } else if (!ParseUnsignedWire(wire, wire_pointer, output.wire, diagnostic)) {
    return false;
  }

  yyjson_val* encode = RequiredProperty(value, "encode", pointer, diagnostic);
  if (encode == nullptr || !ParseEncode(encode, ChildPointer(pointer, "encode"), output.value_type,
                                        supports_computed_length, output.encode, diagnostic)) {
    return false;
  }

  yyjson_val* computed = yyjson_obj_get(value, "computed");
  if (output.encode.source == EncodeSource::COMPUTED) {
    if (computed == nullptr) {
      return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::MISSING_PROPERTY,
                           ChildPointer(pointer, "computed"),
                           "computed encode source requires a computed rule");
    }
    ComputedLengthIr parsed;
    if (!ParseComputedLength(computed, ChildPointer(pointer, "computed"), variable_layout, parsed,
                             diagnostic))
      return false;
    output.computed_length = std::move(parsed);
  } else if (computed != nullptr) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::UNKNOWN_PROPERTY,
                         ChildPointer(pointer, "computed"),
                         "computed rule requires encode.source computed");
  }

  if (yyjson_val* conversion = yyjson_obj_get(value, "conversion")) {
    if (!supports_conversion) {
      return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::UNKNOWN_PROPERTY,
                           ChildPointer(pointer, "conversion"),
                           "conversion is available only in Schema 0.5");
    }
    LinearConversionIr parsed;
    if (!ParseConversion(conversion, ChildPointer(pointer, "conversion"), parsed, diagnostic)) {
      return false;
    }
    output.conversion = std::move(parsed);
  }

  if (output.value_type == ValueType::ENUM) {
    yyjson_val* policy = RequiredProperty(value, "unknown_enum_policy", pointer, diagnostic);
    std::string policy_token;
    if (policy == nullptr || !ReadEnumToken(policy, ChildPointer(pointer, "unknown_enum_policy"),
                                            {"reject", "preserve"}, policy_token, diagnostic)) {
      return false;
    }
    output.unknown_enum_policy =
        policy_token == "reject" ? UnknownEnumPolicy::REJECT : UnknownEnumPolicy::PRESERVE;
    yyjson_val* entries = RequiredProperty(value, "enum_entries", pointer, diagnostic);
    if (entries == nullptr || !ParseEnumEntries(entries, ChildPointer(pointer, "enum_entries"),
                                                output.enum_entries, diagnostic)) {
      return false;
    }
  }

  output.origin.json_pointer = std::string{pointer};
  return true;
}

}  // namespace

bool ParseFields(yyjson_val* value, std::string_view pointer, bool supports_bitfields,
                 bool supports_int64, bool supports_conversion, bool supports_computed_length,
                 bool variable_layout, std::vector<FieldIr>& output,
                 CompileDiagnostic& diagnostic) {
  if (!yyjson_is_arr(value)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         std::string(pointer), "fields must be an array");
  }
  if (yyjson_arr_size(value) == 0U) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::EMPTY_ARRAY,
                         std::string(pointer), "fields must contain at least one field");
  }
  output.clear();
  output.reserve(yyjson_arr_size(value));
  yyjson_arr_iter iterator;
  yyjson_arr_iter_init(value, &iterator);
  std::size_t index = 0U;
  while (yyjson_val* field_value = yyjson_arr_iter_next(&iterator)) {
    FieldIr field;
    if (!ParseField(field_value, IndexPointer(pointer, index), supports_bitfields, supports_int64,
                    supports_conversion, supports_computed_length, variable_layout, field,
                    diagnostic)) {
      return false;
    }
    output.push_back(std::move(field));
    ++index;
  }
  return true;
}

bool ParseBitContainers(yyjson_val* value, std::string_view pointer,
                        std::vector<BitContainerIr>& output, CompileDiagnostic& diagnostic) {
  if (!yyjson_is_arr(value)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         std::string(pointer), "bit_containers must be an array");
  }
  if (yyjson_arr_size(value) == 0U) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::EMPTY_ARRAY,
                         std::string(pointer), "bit_containers must not be empty when present");
  }
  output.clear();
  output.reserve(yyjson_arr_size(value));
  yyjson_arr_iter iterator;
  yyjson_arr_iter_init(value, &iterator);
  std::size_t index = 0U;
  while (yyjson_val* item = yyjson_arr_iter_next(&iterator)) {
    BitContainerIr container;
    if (!ParseBitContainer(item, IndexPointer(pointer, index), container, diagnostic)) {
      return false;
    }
    output.push_back(std::move(container));
    ++index;
  }
  return true;
}

bool ParseIntegrity(yyjson_val* value, std::string_view pointer, bool supports_crc,
                    bool variable_layout, IntegrityIr& output, CompileDiagnostic& diagnostic) {
  if (!yyjson_is_obj(value)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         std::string(pointer), "integrity must be an object");
  }
  if (!ValidateObjectProperties(
          value, pointer,
          supports_crc ? std::initializer_list<std::string_view>{"algorithm", "parameters", "range",
                                                                 "storage"}
                       : std::initializer_list<std::string_view>{"algorithm", "range", "storage"},
          diagnostic)) {
    return false;
  }
  yyjson_val* algorithm = RequiredProperty(value, "algorithm", pointer, diagnostic);
  std::string algorithm_token;
  if (algorithm == nullptr ||
      !ReadEnumToken(algorithm, ChildPointer(pointer, "algorithm"),
                     supports_crc ? std::initializer_list<std::string_view>{"sum8", "crc"}
                                  : std::initializer_list<std::string_view>{"sum8"},
                     algorithm_token, diagnostic)) {
    return false;
  }
  if (algorithm_token == "crc") {
    yyjson_val* parameters = RequiredProperty(value, "parameters", pointer, diagnostic);
    const std::string parameters_pointer = ChildPointer(pointer, "parameters");
    if (parameters == nullptr) {
      return false;
    }
    if (!yyjson_is_obj(parameters)) {
      return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                           parameters_pointer, "CRC parameters must be an object");
    }
    if (!ValidateObjectProperties(parameters, parameters_pointer,
                                  {"width", "poly", "init", "refin", "refout", "xorout"},
                                  diagnostic)) {
      return false;
    }
    std::uint64_t width = 0U;
    if (!ReadRequiredUint64(parameters, "width", parameters_pointer, width, diagnostic)) {
      return false;
    }
    if (width != 16U && width != 32U) {
      return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::INVALID_ENUM_VALUE,
                           ChildPointer(parameters_pointer, "width"), "CRC width must be 16 or 32");
    }
    output.crc_width = static_cast<std::uint8_t>(width);
    const std::size_t digits = static_cast<std::size_t>(width / 4U);
    if (!ReadRequiredCrcHex(parameters, "poly", parameters_pointer, digits, output.crc_polynomial,
                            diagnostic) ||
        !ReadRequiredCrcHex(parameters, "init", parameters_pointer, digits,
                            output.crc_initial_value, diagnostic) ||
        !ReadRequiredBool(parameters, "refin", parameters_pointer, output.crc_reflect_input,
                          diagnostic) ||
        !ReadRequiredBool(parameters, "refout", parameters_pointer, output.crc_reflect_output,
                          diagnostic) ||
        !ReadRequiredCrcHex(parameters, "xorout", parameters_pointer, digits, output.crc_xor_output,
                            diagnostic)) {
      return false;
    }
    if (output.crc_polynomial == 0U || (output.crc_polynomial & 1U) == 0U) {
      return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                           CompileError::INVALID_ENUM_VALUE,
                           ChildPointer(parameters_pointer, "poly"),
                           "CRC polynomial must be nonzero with its low bit set");
    }
    output.algorithm = IntegrityAlgorithm::CRC;
  } else
  {
    if (yyjson_obj_get(value, "parameters") != nullptr) {
      return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::UNKNOWN_PROPERTY,
                           ChildPointer(pointer, "parameters"),
                           "SUM8 does not accept CRC parameters");
    }
    output.algorithm = IntegrityAlgorithm::SUM8;
  }
  yyjson_val* range = RequiredProperty(value, "range", pointer, diagnostic);
  const std::string range_pointer = ChildPointer(pointer, "range");
  if (range == nullptr) {
    return false;
  }
  if (!yyjson_is_obj(range)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         range_pointer, "integrity range must be an object");
  }
  yyjson_val* dynamic_end = yyjson_obj_get(range, "end");
  if (variable_layout && dynamic_end != nullptr) {
    std::string end_token;
    if (!ValidateObjectProperties(range, range_pointer, {"byte_offset", "end"}, diagnostic) ||
        !ReadRequiredUint64(range, "byte_offset", range_pointer, output.range_offset, diagnostic) ||
        !ReadEnumToken(dynamic_end, ChildPointer(range_pointer, "end"), {"payload_end"}, end_token,
                       diagnostic)) {
      return false;
    }
    output.range_ends_at_payload = true;
  } else
  {
    if (!ValidateObjectProperties(range, range_pointer, {"byte_offset", "byte_length"},
                                  diagnostic) ||
        !ReadRequiredUint64(range, "byte_offset", range_pointer, output.range_offset, diagnostic) ||
        !ReadRequiredUint64(range, "byte_length", range_pointer, output.range_length, diagnostic)) {
      return false;
    }
  }
  yyjson_val* storage = RequiredProperty(value, "storage", pointer, diagnostic);
  const std::string storage_pointer = ChildPointer(pointer, "storage");
  if (storage == nullptr) {
    return false;
  }
  if (!yyjson_is_obj(storage)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         storage_pointer, "integrity storage must be an object");
  }
  const bool crc_storage = algorithm_token == "crc";
  if (variable_layout) {
    if (!ValidateObjectProperties(
            storage, storage_pointer,
            crc_storage ? std::initializer_list<std::string_view>{"anchor", "byte_order"}
                        : std::initializer_list<std::string_view>{"anchor"},
            diagnostic)) {
      return false;
    }
    yyjson_val* anchor = RequiredProperty(storage, "anchor", storage_pointer, diagnostic);
    std::string anchor_token;
    if (anchor == nullptr || !ReadEnumToken(anchor, ChildPointer(storage_pointer, "anchor"),
                                            {"payload_end"}, anchor_token, diagnostic)) {
      return false;
    }
    output.storage_at_payload_end = true;
  } else
  {
    if (!ValidateObjectProperties(
            storage, storage_pointer,
            crc_storage ? std::initializer_list<std::string_view>{"byte_offset", "byte_order"}
                        : std::initializer_list<std::string_view>{"byte_offset"},
            diagnostic) ||
        !ReadRequiredUint64(storage, "byte_offset", storage_pointer, output.storage_offset,
                            diagnostic)) {
      return false;
    }
  }
  if (crc_storage) {
    yyjson_val* byte_order = RequiredProperty(storage, "byte_order", storage_pointer, diagnostic);
    std::string byte_order_token;
    if (byte_order == nullptr ||
        !ReadEnumToken(byte_order, ChildPointer(storage_pointer, "byte_order"),
                       {"big_endian", "little_endian"}, byte_order_token, diagnostic)) {
      return false;
    }
    output.storage_byte_order =
        byte_order_token == "big_endian" ? ByteOrder::BIG : ByteOrder::LITTLE;
  }
  output.origin.json_pointer = std::string{pointer};
  output.range_origin.json_pointer = range_pointer;
  output.storage_origin.json_pointer = storage_pointer;
  return true;
}

bool ParseBoundedPayloadLayout(yyjson_val* value, std::string_view pointer,
                               BoundedPayloadIr& output, CompileDiagnostic& diagnostic) {
  if (!yyjson_is_obj(value)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         std::string{pointer}, "layout must be an object");
  }
  if (!ValidateObjectProperties(value, pointer,
                                {"kind", "header_length_bytes", "payload_field_id",
                                 "min_payload_bytes", "max_payload_bytes"},
                                diagnostic)) {
    return false;
  }
  yyjson_val* kind = RequiredProperty(value, "kind", pointer, diagnostic);
  std::string kind_token;
  if (kind == nullptr ||
      !ReadEnumToken(kind, ChildPointer(pointer, "kind"), {"bounded_payload"}, kind_token,
                     diagnostic) ||
      !ReadRequiredUint64(value, "header_length_bytes", pointer, output.header_length,
                          diagnostic) ||
      !ReadRequiredId(value, "payload_field_id", pointer, output.payload_field_id, diagnostic) ||
      !ReadRequiredUint64(value, "min_payload_bytes", pointer, output.min_payload_length,
                          diagnostic) ||
      !ReadRequiredUint64(value, "max_payload_bytes", pointer, output.max_payload_length,
                          diagnostic)) {
    return false;
  }
  if (output.header_length == 0U) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::INTEGER_OUT_OF_RANGE,
                         ChildPointer(pointer, "header_length_bytes"),
                         "bounded payload header must contain at least one byte");
  }
  output.origin.json_pointer = std::string{pointer};
  return true;
}

}  // namespace pae::config_compiler::compiler_internal
