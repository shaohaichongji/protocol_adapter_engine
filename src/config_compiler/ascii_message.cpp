#include "schema_reader_internal.h"
#include "message_parser_internal.h"
#include "compiler_diagnostic_internal.h"
#include <utility>

namespace pae::config_compiler::compiler_internal {

namespace {

void AddAllowedAscii(std::uint8_t value, WireIr& wire) noexcept {
  if (value < 64U) {
    wire.allowed_ascii_low |= std::uint64_t{1U} << value;
  } else {
    wire.allowed_ascii_high |= std::uint64_t{1U} << (value - 64U);
  }
}

bool ParseTextField(yyjson_val* value, std::string_view pointer, FieldIr& output,
                    CompileDiagnostic& diagnostic) {
  if (!yyjson_is_obj(value)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         std::string{pointer}, "text field must be an object");
  }
  if (!ValidateObjectProperties(
          value, pointer,
          {"id", "display_name", "description", "source_ref", "value_type", "wire", "encode"},
          diagnostic) ||
      !ReadRequiredId(value, "id", pointer, output.id, diagnostic) ||
      !ReadRequiredString(value, "display_name", pointer, 1U, 256U, output.display_name,
                          diagnostic) ||
      !ReadRequiredString(value, "description", pointer, 0U, 1024U, output.description,
                          diagnostic) ||
      !ReadRequiredString(value, "source_ref", pointer, 1U, 512U, output.source_ref, diagnostic)) {
    return false;
  }
  yyjson_val* value_type = RequiredProperty(value, "value_type", pointer, diagnostic);
  std::string value_type_token;
  if (value_type == nullptr || !ReadEnumToken(value_type, ChildPointer(pointer, "value_type"),
                                              {"BYTES"}, value_type_token, diagnostic)) {
    return false;
  }
  output.value_type = ValueType::BYTES;
  yyjson_val* wire = RequiredProperty(value, "wire", pointer, diagnostic);
  const std::string wire_pointer = ChildPointer(pointer, "wire");
  if (wire == nullptr || !yyjson_is_obj(wire)) {
    return wire == nullptr
               ? false
               : SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                               wire_pointer, "text wire must be an object");
  }
  if (!ValidateObjectProperties(
          wire, wire_pointer,
          {"codec", "min_byte_length", "max_byte_length", "allowed_control_bytes"}, diagnostic)) {
    return false;
  }
  yyjson_val* codec = RequiredProperty(wire, "codec", wire_pointer, diagnostic);
  std::string codec_token;
  if (codec == nullptr ||
      !ReadEnumToken(codec, ChildPointer(wire_pointer, "codec"), {"ascii_text"}, codec_token,
                     diagnostic) ||
      !ReadRequiredUint64(wire, "min_byte_length", wire_pointer, output.wire.text_min_length,
                          diagnostic) ||
      !ReadRequiredUint64(wire, "max_byte_length", wire_pointer, output.wire.text_max_length,
                          diagnostic)) {
    return false;
  }
  output.wire.codec = WireCodec::ASCII_TEXT;
  for (std::uint8_t character = 0x20U; character <= 0x7EU; ++character) {
    AddAllowedAscii(character, output.wire);
  }
  if (yyjson_val* controls = yyjson_obj_get(wire, "allowed_control_bytes")) {
    std::string encoded;
    std::vector<std::uint8_t> decoded;
    if (!ReadString(controls, ChildPointer(wire_pointer, "allowed_control_bytes"), 2U, 98U, encoded,
                    diagnostic) ||
        !ParseHexBytes(encoded, decoded)) {
      return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::INVALID_HEX_BYTES,
                           ChildPointer(wire_pointer, "allowed_control_bytes"),
                           "allowed_control_bytes must be canonical uppercase hexadecimal");
    }
    int previous = -1;
    for (const std::uint8_t character : decoded) {
      if ((character > 0x1FU && character != 0x7FU) || static_cast<int>(character) <= previous) {
        return SetDiagnostic(
            diagnostic, CompileStage::DOMAIN_VALIDATION, CompileError::ASCII_CONTROL_BYTE_INVALID,
            ChildPointer(wire_pointer, "allowed_control_bytes"),
            "control bytes must be unique, ascending, and outside printable ASCII");
      }
      AddAllowedAscii(character, output.wire);
      previous = character;
    }
  }
  if (yyjson_val* encode = yyjson_obj_get(value, "encode")) {
    if (!ParseEncode(encode, ChildPointer(pointer, "encode"), ValueType::BYTES, false,
                     output.encode, diagnostic) ||
        output.encode.source != EncodeSource::INPUT) {
      return false;
    }
  }
  output.wire.origin.json_pointer = wire_pointer;
  output.origin.json_pointer = std::string{pointer};
  return true;
}

bool ParseTextFields(yyjson_val* value, std::string_view pointer, std::vector<FieldIr>& output,
                     CompileDiagnostic& diagnostic) {
  if (!yyjson_is_arr(value)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         std::string{pointer}, "text fields must be an array");
  }
  output.clear();
  output.reserve(yyjson_arr_size(value));
  yyjson_arr_iter iterator;
  yyjson_arr_iter_init(value, &iterator);
  std::size_t index = 0U;
  while (yyjson_val* field = yyjson_arr_iter_next(&iterator)) {
    FieldIr parsed;
    if (!ParseTextField(field, IndexPointer(pointer, index), parsed, diagnostic)) return false;
    output.push_back(std::move(parsed));
    ++index;
  }
  return true;
}

bool ParseTextAction(yyjson_val* value, std::string_view pointer, TextActionIr& output,
                     CompileDiagnostic& diagnostic) {
  if (!yyjson_is_obj(value)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         std::string{pointer}, "text action must be an object");
  }
  if (!ValidateObjectProperties(value, pointer, {"segments"}, diagnostic)) return false;
  yyjson_val* segments = RequiredProperty(value, "segments", pointer, diagnostic);
  const std::string segments_pointer = ChildPointer(pointer, "segments");
  if (segments == nullptr || !yyjson_is_arr(segments)) {
    return segments == nullptr
               ? false
               : SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                               segments_pointer, "segments must be an array");
  }
  if (yyjson_arr_size(segments) == 0U) {
    return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                         CompileError::ASCII_TEMPLATE_EMPTY, segments_pointer,
                         "a declared text action must contain at least one segment");
  }
  output.segments.reserve(yyjson_arr_size(segments));
  yyjson_arr_iter iterator;
  yyjson_arr_iter_init(segments, &iterator);
  std::size_t index = 0U;
  while (yyjson_val* segment = yyjson_arr_iter_next(&iterator)) {
    const std::string segment_pointer = IndexPointer(segments_pointer, index);
    if (!yyjson_is_obj(segment)) {
      return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                           segment_pointer, "text segment must be an object");
    }
    yyjson_val* kind = RequiredProperty(segment, "kind", segment_pointer, diagnostic);
    std::string kind_token;
    if (kind == nullptr || !ReadEnumToken(kind, ChildPointer(segment_pointer, "kind"),
                                          {"literal", "field"}, kind_token, diagnostic)) {
      return false;
    }
    TextSegmentIr parsed;
    parsed.origin.json_pointer = segment_pointer;
    if (kind_token == "literal") {
      if (!ValidateObjectProperties(segment, segment_pointer, {"kind", "text"}, diagnostic)) {
        return false;
      }
      std::string text;
      if (!ReadRequiredString(segment, "text", segment_pointer, 1U, 64U * 1024U, text,
                              diagnostic)) {
        return false;
      }
      for (const unsigned char character : text) {
        if (character > 0x7FU) {
          return SetDiagnostic(
              diagnostic, CompileStage::DOMAIN_VALIDATION, CompileError::ASCII_LITERAL_INVALID,
              ChildPointer(segment_pointer, "text"), "literal text must contain ASCII bytes only");
        }
      }
      parsed.kind = TextSegmentKind::LITERAL;
      parsed.literal.assign(text.begin(), text.end());
    } else {
      if (!ValidateObjectProperties(segment, segment_pointer, {"kind", "field_id"}, diagnostic) ||
          !ReadRequiredId(segment, "field_id", segment_pointer, parsed.field_id, diagnostic)) {
        return false;
      }
      parsed.kind = TextSegmentKind::FIELD;
    }
    output.segments.push_back(std::move(parsed));
    ++index;
  }
  return true;
}

}  // namespace

bool ParseTextMessage(yyjson_val* value, std::string_view pointer, MessageIr& output,
                      CompileDiagnostic& diagnostic) {
  if (!yyjson_is_obj(value)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         std::string{pointer}, "text message must be an object");
  }
  if (!ValidateObjectProperties(
          value, pointer,
          {"id", "display_name", "description", "source_ref", "direction_id", "layout", "fields"},
          diagnostic) ||
      !ReadRequiredId(value, "id", pointer, output.id, diagnostic) ||
      !ReadRequiredString(value, "display_name", pointer, 1U, 256U, output.display_name,
                          diagnostic) ||
      !ReadRequiredString(value, "description", pointer, 0U, 1024U, output.description,
                          diagnostic) ||
      !ReadRequiredString(value, "source_ref", pointer, 1U, 512U, output.source_ref, diagnostic) ||
      !ReadRequiredId(value, "direction_id", pointer, output.direction_id, diagnostic)) {
    return false;
  }
  yyjson_val* layout = RequiredProperty(value, "layout", pointer, diagnostic);
  const std::string layout_pointer = ChildPointer(pointer, "layout");
  if (layout == nullptr || !yyjson_is_obj(layout)) {
    return layout == nullptr
               ? false
               : SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                               layout_pointer, "text layout must be an object");
  }
  if (!ValidateObjectProperties(layout, layout_pointer, {"kind", "encoding", "decode", "encode"},
                                diagnostic)) {
    return false;
  }
  yyjson_val* kind = RequiredProperty(layout, "kind", layout_pointer, diagnostic);
  yyjson_val* encoding = RequiredProperty(layout, "encoding", layout_pointer, diagnostic);
  std::string kind_token;
  std::string encoding_token;
  if (kind == nullptr || encoding == nullptr ||
      !ReadEnumToken(kind, ChildPointer(layout_pointer, "kind"), {"text"}, kind_token,
                     diagnostic) ||
      !ReadEnumToken(encoding, ChildPointer(layout_pointer, "encoding"), {"ascii"}, encoding_token,
                     diagnostic)) {
    return false;
  }
  AsciiTextLayoutIr parsed_layout;
  parsed_layout.origin.json_pointer = layout_pointer;
  if (yyjson_val* decode = yyjson_obj_get(layout, "decode")) {
    TextActionIr action;
    if (!ParseTextAction(decode, ChildPointer(layout_pointer, "decode"), action, diagnostic)) {
      return false;
    }
    parsed_layout.decode = std::move(action);
  }
  if (yyjson_val* encode = yyjson_obj_get(layout, "encode")) {
    TextActionIr action;
    if (!ParseTextAction(encode, ChildPointer(layout_pointer, "encode"), action, diagnostic)) {
      return false;
    }
    parsed_layout.encode = std::move(action);
  }
  if (!parsed_layout.decode.has_value() && !parsed_layout.encode.has_value()) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::MISSING_PROPERTY,
                         layout_pointer, "text layout requires decode or encode");
  }
  yyjson_val* fields = RequiredProperty(value, "fields", pointer, diagnostic);
  if (fields == nullptr ||
      !ParseTextFields(fields, ChildPointer(pointer, "fields"), output.fields, diagnostic)) {
    return false;
  }
  output.ascii_text = std::move(parsed_layout);
  output.origin.json_pointer = std::string{pointer};
  return true;
}

}  // namespace pae::config_compiler::compiler_internal
