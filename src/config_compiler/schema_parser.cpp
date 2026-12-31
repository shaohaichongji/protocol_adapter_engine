#include "schema_parser_internal.h"
#include "schema_reader_internal.h"
#include "message_parser_internal.h"
#include "compiler_diagnostic_internal.h"
#include <utility>

namespace pae::config_compiler::compiler_internal {

namespace {

bool ParseFramingProfile(yyjson_val* value, std::string_view pointer, bool supports_stream,
                         bool supports_ascii_stream, FramingProfileIr& output,
                         CompileDiagnostic& diagnostic) {
  if (!yyjson_is_obj(value)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         std::string(pointer), "framing profile must be an object");
  }
  if (!ValidateObjectProperties(
          value, pointer,
          supports_stream || supports_ascii_stream
              ? std::initializer_list<std::string_view>{"id", "display_name", "description",
                                                        "source_ref", "input_kind", "strategy",
                                                        "frame_length_bytes", "sync_bytes",
                                                        "length_field", "minimum_frame_length",
                                                        "maximum_frame_length", "terminator_text"}
              : std::initializer_list<std::string_view>{"id", "display_name", "description",
                                                        "source_ref", "input_kind"},
          diagnostic)) {
    return false;
  }
  if (!ReadRequiredId(value, "id", pointer, output.id, diagnostic) ||
      !ReadRequiredString(value, "display_name", pointer, 1U, 256U, output.display_name,
                          diagnostic) ||
      !ReadRequiredString(value, "description", pointer, 0U, 1024U, output.description,
                          diagnostic) ||
      !ReadRequiredString(value, "source_ref", pointer, 1U, 512U, output.source_ref, diagnostic)) {
    return false;
  }
  yyjson_val* input_kind = RequiredProperty(value, "input_kind", pointer, diagnostic);
  std::string input_kind_token;
  if (input_kind == nullptr ||
      !ReadEnumToken(
          input_kind, ChildPointer(pointer, "input_kind"),
          (supports_stream || supports_ascii_stream)
              ? std::initializer_list<std::string_view>{"complete_record", "stream_chunk"}
              : std::initializer_list<std::string_view>{"complete_record"},
          input_kind_token, diagnostic)) {
    return false;
  }
  output.input_kind = InputKind::COMPLETE_RECORD;
  if (input_kind_token == "stream_chunk") {
    output.input_kind = InputKind::STREAM_CHUNK;
    yyjson_val* strategy_value = RequiredProperty(value, "strategy", pointer, diagnostic);
    std::string strategy;
    if (strategy_value == nullptr ||
        !ReadEnumToken(
            strategy_value, ChildPointer(pointer, "strategy"),
            supports_ascii_stream
                ? std::initializer_list<std::string_view>{"ascii_crlf"}
                : std::initializer_list<std::string_view>{"fixed_length", "sync_fixed_length",
                                                          "sync_length_field"},
            strategy, diagnostic)) {
      return false;
    }
    if (strategy == "ascii_crlf") {
      output.strategy = FramingStrategy::ASCII_CRLF;
      std::string terminator;
      if (!ReadRequiredString(value, "terminator_text", pointer, 2U, 2U, terminator, diagnostic)) {
        return false;
      }
      if (terminator != "\r\n") {
        return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                             CompileError::ASCII_STREAM_TERMINATOR_INVALID,
                             ChildPointer(pointer, "terminator_text"),
                             "ASCII stream terminator must be exactly CRLF");
      }
      output.sync_bytes = {0x0DU, 0x0AU};
      if (!ReadRequiredUint64(value, "maximum_frame_length", pointer, output.maximum_frame_length,
                              diagnostic)) {
        return false;
      }
      if (output.maximum_frame_length < 2U) {
        return SetDiagnostic(diagnostic, CompileStage::DOMAIN_VALIDATION,
                             CompileError::ASCII_STREAM_PROFILE_MISMATCH,
                             ChildPointer(pointer, "maximum_frame_length"),
                             "ASCII stream maximum_frame_length must include CRLF");
      }
      for (const std::string_view name :
           {"frame_length_bytes", "sync_bytes", "length_field", "minimum_frame_length"}) {
        if (yyjson_obj_get(value, std::string{name}.c_str()) != nullptr) {
          return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::UNKNOWN_PROPERTY,
                               ChildPointer(pointer, name),
                               "ASCII CRLF profile contains a member from another strategy");
        }
      }
    } else if (strategy == "fixed_length" || strategy == "sync_fixed_length") {
      if (yyjson_obj_get(value, "terminator_text") != nullptr) {
        return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::UNKNOWN_PROPERTY,
                             ChildPointer(pointer, "terminator_text"),
                             "binary stream profile cannot contain terminator_text");
      }
      output.strategy = strategy == "fixed_length" ? FramingStrategy::FIXED_LENGTH
                                                   : FramingStrategy::SYNC_FIXED_LENGTH;
      if (!ReadRequiredUint64(value, "frame_length_bytes", pointer, output.frame_length_bytes,
                              diagnostic)) {
        return false;
      }
      const auto reject_foreign_member = [&](std::string_view name) {
        return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::UNKNOWN_PROPERTY,
                             ChildPointer(pointer, name),
                             "framing strategy contains a member from another strategy");
      };
      if (yyjson_obj_get(value, "length_field") != nullptr)
        return reject_foreign_member("length_field");
      if (yyjson_obj_get(value, "minimum_frame_length") != nullptr)
        return reject_foreign_member("minimum_frame_length");
      if (yyjson_obj_get(value, "maximum_frame_length") != nullptr)
        return reject_foreign_member("maximum_frame_length");
      if (strategy == "fixed_length" && yyjson_obj_get(value, "sync_bytes") != nullptr)
        return reject_foreign_member("sync_bytes");
    } else {
      if (yyjson_obj_get(value, "terminator_text") != nullptr) {
        return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::UNKNOWN_PROPERTY,
                             ChildPointer(pointer, "terminator_text"),
                             "binary stream profile cannot contain terminator_text");
      }
      output.strategy = FramingStrategy::SYNC_LENGTH_FIELD;
      if (yyjson_obj_get(value, "frame_length_bytes") != nullptr) {
        return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::UNKNOWN_PROPERTY,
                             ChildPointer(pointer, "frame_length_bytes"),
                             "framing strategy contains a member from another strategy");
      }
      if (!ReadRequiredUint64(value, "minimum_frame_length", pointer, output.minimum_frame_length,
                              diagnostic) ||
          !ReadRequiredUint64(value, "maximum_frame_length", pointer, output.maximum_frame_length,
                              diagnostic)) {
        return false;
      }
      yyjson_val* length_field = RequiredProperty(value, "length_field", pointer, diagnostic);
      const std::string length_pointer = ChildPointer(pointer, "length_field");
      if (length_field == nullptr || !yyjson_is_obj(length_field)) {
        return length_field == nullptr ? false
                                       : SetDiagnostic(diagnostic, CompileStage::STRUCTURAL,
                                                       CompileError::TYPE_MISMATCH, length_pointer,
                                                       "length_field must be an object");
      }
      if (!ValidateObjectProperties(length_field, length_pointer,
                                    {"byte_offset", "byte_width", "byte_order"}, diagnostic) ||
          !ReadRequiredUint64(length_field, "byte_offset", length_pointer,
                              output.length_field_offset, diagnostic) ||
          !ReadRequiredUint64(length_field, "byte_width", length_pointer, output.length_field_width,
                              diagnostic)) {
        return false;
      }
      if (output.length_field_width != 1U && output.length_field_width != 2U &&
          output.length_field_width != 4U) {
        return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::INVALID_ENUM_VALUE,
                             ChildPointer(length_pointer, "byte_width"),
                             "stream length_field byte_width must be 1, 2, or 4");
      }
      yyjson_val* byte_order = yyjson_obj_get(length_field, "byte_order");
      if (output.length_field_width == 1U) {
        if (byte_order != nullptr) {
          return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::UNKNOWN_PROPERTY,
                               ChildPointer(length_pointer, "byte_order"),
                               "one-byte length_field must omit byte_order");
        }
      } else {
        std::string order;
        if (byte_order == nullptr ||
            !ReadEnumToken(byte_order, ChildPointer(length_pointer, "byte_order"),
                           {"big_endian", "little_endian"}, order, diagnostic)) {
          return byte_order == nullptr
                     ? SetDiagnostic(diagnostic, CompileStage::STRUCTURAL,
                                     CompileError::MISSING_PROPERTY,
                                     ChildPointer(length_pointer, "byte_order"),
                                     "multi-byte length_field requires byte_order")
                     : false;
        }
        output.length_field_byte_order = order == "big_endian" ? ByteOrder::BIG : ByteOrder::LITTLE;
      }
    }
    if (strategy != "fixed_length" && strategy != "ascii_crlf") {
      yyjson_val* sync = RequiredProperty(value, "sync_bytes", pointer, diagnostic);
      std::string sync_text;
      if (sync == nullptr || !ReadString(sync, ChildPointer(pointer, "sync_bytes"), 1U,
                                         3U * 64U - 1U, sync_text, diagnostic)) {
        return false;
      }
      if (!ParseHexBytes(sync_text, output.sync_bytes) || output.sync_bytes.empty()) {
        return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::INVALID_HEX_BYTES,
                             ChildPointer(pointer, "sync_bytes"),
                             "sync_bytes must be a non-empty canonical hex byte string");
      }
    }
  } else {
    for (const std::string_view name :
         {"strategy", "frame_length_bytes", "sync_bytes", "length_field", "minimum_frame_length",
          "maximum_frame_length", "terminator_text"}) {
      if (yyjson_obj_get(value, std::string{name}.c_str()) != nullptr) {
        return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::UNKNOWN_PROPERTY,
                             ChildPointer(pointer, name),
                             "complete_record framing profile cannot contain stream members");
      }
    }
  }
  output.origin.json_pointer = std::string{pointer};
  return true;
}

bool ParseStringIdArray(yyjson_val* value, std::string_view pointer,
                        std::vector<std::string>& output, CompileDiagnostic& diagnostic) {
  if (!yyjson_is_arr(value)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         std::string(pointer), "expected an array of stable IDs");
  }
  if (yyjson_arr_size(value) == 0U) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::EMPTY_ARRAY,
                         std::string(pointer), "array must contain at least one item");
  }
  output.clear();
  output.reserve(yyjson_arr_size(value));
  yyjson_arr_iter iterator;
  yyjson_arr_iter_init(value, &iterator);
  std::size_t index = 0U;
  while (yyjson_val* element = yyjson_arr_iter_next(&iterator)) {
    std::string id;
    if (!ReadStableId(element, IndexPointer(pointer, index), id, diagnostic)) {
      return false;
    }
    output.push_back(std::move(id));
    ++index;
  }
  return true;
}

bool ParsePipeline(yyjson_val* value, std::string_view pointer, PipelineIr& output,
                   CompileDiagnostic& diagnostic) {
  if (!yyjson_is_obj(value)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         std::string(pointer), "pipeline must be an object");
  }
  if (!ValidateObjectProperties(value, pointer,
                                {"id", "display_name", "description", "source_ref", "direction_id",
                                 "input_framing_profile_id", "message_ids"},
                                diagnostic)) {
    return false;
  }
  if (!ReadRequiredId(value, "id", pointer, output.id, diagnostic) ||
      !ReadRequiredString(value, "display_name", pointer, 1U, 256U, output.display_name,
                          diagnostic) ||
      !ReadRequiredString(value, "description", pointer, 0U, 1024U, output.description,
                          diagnostic) ||
      !ReadRequiredString(value, "source_ref", pointer, 1U, 512U, output.source_ref, diagnostic) ||
      !ReadRequiredId(value, "direction_id", pointer, output.direction_id, diagnostic) ||
      !ReadRequiredId(value, "input_framing_profile_id", pointer, output.input_framing_profile_id,
                      diagnostic)) {
    return false;
  }
  yyjson_val* message_ids = RequiredProperty(value, "message_ids", pointer, diagnostic);
  if (message_ids == nullptr ||
      !ParseStringIdArray(message_ids, ChildPointer(pointer, "message_ids"), output.message_ids,
                          diagnostic)) {
    return false;
  }
  output.origin.json_pointer = std::string{pointer};
  return true;
}

bool ParseMatcherClause(yyjson_val* value, std::string_view pointer, MatcherClauseIr& output,
                        CompileDiagnostic& diagnostic) {
  if (!yyjson_is_obj(value)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         std::string(pointer), "matcher clause must be an object");
  }
  yyjson_val* kind_value = RequiredProperty(value, "kind", pointer, diagnostic);
  std::string kind;
  if (kind_value == nullptr ||
      !ReadEnumToken(kind_value, ChildPointer(pointer, "kind"),
                     {"frame_length_equals", "fixed_bytes"}, kind, diagnostic)) {
    return false;
  }

  if (kind == "frame_length_equals") {
    if (!ValidateObjectProperties(value, pointer, {"kind", "length_bytes"}, diagnostic) ||
        !ReadRequiredUint64(value, "length_bytes", pointer, output.length_bytes, diagnostic)) {
      return false;
    }
    if (output.length_bytes == 0U || output.length_bytes > 1024U * 1024U) {
      return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::INTEGER_OUT_OF_RANGE,
                           ChildPointer(pointer, "length_bytes"),
                           "matcher length must be in the range 1..1048576");
    }
    output.kind = MatcherKind::FRAME_LENGTH_EQUALS;
  } else {
    if (!ValidateObjectProperties(value, pointer, {"kind", "byte_offset", "bytes"}, diagnostic) ||
        !ReadRequiredUint64(value, "byte_offset", pointer, output.byte_offset, diagnostic)) {
      return false;
    }
    if (output.byte_offset >= 1024U * 1024U) {
      return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::INTEGER_OUT_OF_RANGE,
                           ChildPointer(pointer, "byte_offset"),
                           "matcher byte offset must be less than 1048576");
    }
    std::string bytes;
    if (!ReadRequiredString(value, "bytes", pointer, 2U, 3U * 1024U * 1024U, bytes, diagnostic)) {
      return false;
    }
    if (!ParseHexBytes(bytes, output.bytes)) {
      return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::INVALID_HEX_BYTES,
                           ChildPointer(pointer, "bytes"),
                           "fixed byte pattern must be uppercase 'AA BB' form");
    }
    output.kind = MatcherKind::FIXED_BYTES;
  }
  output.origin.json_pointer = std::string{pointer};
  return true;
}

bool ParseMatcher(yyjson_val* value, std::string_view pointer, std::vector<MatcherClauseIr>& output,
                  CompileDiagnostic& diagnostic) {
  if (!yyjson_is_obj(value)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         std::string(pointer), "matcher must be an object");
  }
  if (!ValidateObjectProperties(value, pointer, {"all"}, diagnostic)) {
    return false;
  }
  yyjson_val* all = RequiredProperty(value, "all", pointer, diagnostic);
  const std::string all_pointer = ChildPointer(pointer, "all");
  if (all == nullptr) {
    return false;
  }
  if (!yyjson_is_arr(all)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         all_pointer, "matcher all must be an array");
  }
  if (yyjson_arr_size(all) == 0U) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::EMPTY_ARRAY,
                         all_pointer, "matcher all must contain at least one clause");
  }
  output.clear();
  output.reserve(yyjson_arr_size(all));
  yyjson_arr_iter iterator;
  yyjson_arr_iter_init(all, &iterator);
  std::size_t index = 0U;
  while (yyjson_val* clause_value = yyjson_arr_iter_next(&iterator)) {
    MatcherClauseIr clause;
    if (!ParseMatcherClause(clause_value, IndexPointer(all_pointer, index), clause, diagnostic)) {
      return false;
    }
    output.push_back(std::move(clause));
    ++index;
  }
  return true;
}

bool ParseMessage(yyjson_val* value, std::string_view pointer, bool supports_bitfields,
                  bool supports_integrity, bool supports_crc, bool supports_int64,
                  bool supports_conversion, bool supports_computed_length,
                  bool supports_variable_layout, MessageIr& output, CompileDiagnostic& diagnostic) {
  if (!yyjson_is_obj(value)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         std::string(pointer), "message must be an object");
  }
  if (!ValidateObjectProperties(
          value, pointer,
          supports_variable_layout
              ? std::initializer_list<std::string_view>{"id", "display_name", "description",
                                                        "source_ref", "direction_id",
                                                        "frame_length_bytes", "layout", "matcher",
                                                        "bit_containers", "integrity", "fields"}
          : supports_integrity
              ? std::initializer_list<std::string_view>{"id", "display_name", "description",
                                                        "source_ref", "direction_id",
                                                        "frame_length_bytes", "matcher",
                                                        "bit_containers", "integrity", "fields"}
          : supports_bitfields
              ? std::initializer_list<std::string_view>{"id", "display_name", "description",
                                                        "source_ref", "direction_id",
                                                        "frame_length_bytes", "matcher",
                                                        "bit_containers", "fields"}
              : std::initializer_list<std::string_view>{"id", "display_name", "description",
                                                        "source_ref", "direction_id",
                                                        "frame_length_bytes", "matcher", "fields"},
          diagnostic)) {
    return false;
  }
  if (!ReadRequiredId(value, "id", pointer, output.id, diagnostic) ||
      !ReadRequiredString(value, "display_name", pointer, 1U, 256U, output.display_name,
                          diagnostic) ||
      !ReadRequiredString(value, "description", pointer, 0U, 1024U, output.description,
                          diagnostic) ||
      !ReadRequiredString(value, "source_ref", pointer, 1U, 512U, output.source_ref, diagnostic) ||
      !ReadRequiredId(value, "direction_id", pointer, output.direction_id, diagnostic)) {
    return false;
  }
  yyjson_val* layout = yyjson_obj_get(value, "layout");
  const bool variable_layout = supports_variable_layout && layout != nullptr;
  if (variable_layout) {
    if (yyjson_obj_get(value, "frame_length_bytes") != nullptr) {
      return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::UNKNOWN_PROPERTY,
                           ChildPointer(pointer, "frame_length_bytes"),
                           "bounded payload Message must omit frame_length_bytes");
    }
    BoundedPayloadIr parsed;
    if (!ParseBoundedPayloadLayout(layout, ChildPointer(pointer, "layout"), parsed, diagnostic)) {
      return false;
    }
    output.bounded_payload = std::move(parsed);
  } else
  {
    if (!ReadRequiredUint64(value, "frame_length_bytes", pointer, output.frame_length_bytes,
                            diagnostic)) {
      return false;
    }
  }
  if (!variable_layout &&
      (output.frame_length_bytes == 0U || output.frame_length_bytes > 1024U * 1024U)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::INTEGER_OUT_OF_RANGE,
                         ChildPointer(pointer, "frame_length_bytes"),
                         "frame length must be in the range 1..1048576");
  }
  yyjson_val* matcher = RequiredProperty(value, "matcher", pointer, diagnostic);
  yyjson_val* fields = RequiredProperty(value, "fields", pointer, diagnostic);
  if (matcher == nullptr || fields == nullptr ||
      !ParseMatcher(matcher, ChildPointer(pointer, "matcher"), output.matcher_clauses,
                    diagnostic) ||
      !ParseFields(fields, ChildPointer(pointer, "fields"), supports_bitfields, supports_int64,
                   supports_conversion, supports_computed_length, variable_layout, output.fields,
                   diagnostic)) {
    return false;
  }
  if (supports_bitfields) {
    if (yyjson_val* containers = yyjson_obj_get(value, "bit_containers")) {
      if (!ParseBitContainers(containers, ChildPointer(pointer, "bit_containers"),
                              output.bit_containers, diagnostic)) {
        return false;
      }
    }
  }
  if (supports_integrity) {
    if (yyjson_val* integrity = yyjson_obj_get(value, "integrity")) {
      IntegrityIr parsed;
      if (!ParseIntegrity(integrity, ChildPointer(pointer, "integrity"), supports_crc,
                          variable_layout, parsed, diagnostic)) {
        return false;
      }
      output.integrity = std::move(parsed);
    }
  }
  output.origin.json_pointer = std::string{pointer};
  return true;
}

template <typename Item, typename ParseItem>
bool ParseObjectArray(yyjson_val* value, std::string_view pointer, std::vector<Item>& output,
                      ParseItem parse_item, CompileDiagnostic& diagnostic) {
  if (!yyjson_is_arr(value)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::TYPE_MISMATCH,
                         std::string(pointer), "expected an array");
  }
  if (yyjson_arr_size(value) == 0U) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::EMPTY_ARRAY,
                         std::string(pointer), "array must contain at least one item");
  }
  output.clear();
  output.reserve(yyjson_arr_size(value));
  yyjson_arr_iter iterator;
  yyjson_arr_iter_init(value, &iterator);
  std::size_t index = 0U;
  while (yyjson_val* item_value = yyjson_arr_iter_next(&iterator)) {
    Item item;
    if (!parse_item(item_value, IndexPointer(pointer, index), item, diagnostic)) {
      return false;
    }
    output.push_back(std::move(item));
    ++index;
  }
  return true;
}

}  // namespace

// 先检查形状、必需属性及版本，再分派允许能力；版本与编译开关共同控制准入。
// ASCII 使用独立消息解析分支，不把较新版本机械解释成所有 Binary 能力的并集。
bool BuildSchemaIr(yyjson_val* root, SchemaIr& output, CompileDiagnostic& diagnostic) {
  if (!yyjson_is_obj(root)) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::ROOT_MUST_BE_OBJECT,
                         "", "PAE protocol package root must be an object");
  }
  if (!ValidateObjectProperties(
          root, "",
          {"schema_version", "protocol_id", "protocol_version", "display_name", "description",
           "source_ref", "resource_profile", "framing_profiles", "pipelines", "messages"},
          diagnostic)) {
    return false;
  }

  if (!ReadRequiredString(root, "schema_version", "", 1U, 16U, output.schema_version, diagnostic) ||
      !ReadRequiredId(root, "protocol_id", "", output.protocol_id, diagnostic) ||
      !ReadRequiredString(root, "protocol_version", "", 1U, 64U, output.protocol_version,
                          diagnostic) ||
      !ReadRequiredString(root, "display_name", "", 1U, 256U, output.display_name, diagnostic) ||
      !ReadRequiredString(root, "source_ref", "", 1U, 512U, output.source_ref, diagnostic)) {
    return false;
  }
  const bool supported_schema = output.schema_version == "0.1" || output.schema_version == "0.2" ||
                                output.schema_version == "0.3" || output.schema_version == "0.4" ||
                                output.schema_version == "0.5"
                                || output.schema_version == "0.6"
                                || output.schema_version == "0.7"
                                || output.schema_version == "0.8"
                                || output.schema_version == "0.9"
                                || output.schema_version == "0.10"
                                || output.schema_version == "0.11"
      ;
  if (!supported_schema) {
    return SetDiagnostic(diagnostic, CompileStage::STRUCTURAL, CompileError::INVALID_ENUM_VALUE,
                         "/schema_version",
                         "schema_version is not supported by this compiler build");
  }

  if (yyjson_val* description = yyjson_obj_get(root, "description")) {
    if (!ReadString(description, "/description", 0U, 1024U, output.description, diagnostic)) {
      return false;
    }
  }

  yyjson_val* profile = RequiredProperty(root, "resource_profile", "", diagnostic);
  std::string profile_token;
  if (profile == nullptr || !ReadEnumToken(profile, "/resource_profile", {"desktop", "constrained"},
                                           profile_token, diagnostic)) {
    return false;
  }
  output.resource_profile =
      profile_token == "desktop" ? ResourceProfile::DESKTOP : ResourceProfile::CONSTRAINED;

  yyjson_val* framing_profiles = RequiredProperty(root, "framing_profiles", "", diagnostic);
  yyjson_val* pipelines = RequiredProperty(root, "pipelines", "", diagnostic);
  yyjson_val* messages = RequiredProperty(root, "messages", "", diagnostic);
  if (framing_profiles == nullptr || pipelines == nullptr || messages == nullptr) {
    return false;
  }
  return ParseObjectArray(
             framing_profiles, "/framing_profiles", output.framing_profiles,
             [&output](yyjson_val* value, std::string_view pointer, FramingProfileIr& framing,
                       CompileDiagnostic& item_diagnostic) {
               return ParseFramingProfile(value, pointer, output.schema_version == "0.9",
                                          output.schema_version == "0.11",
                                          framing, item_diagnostic);
             },
             diagnostic) &&
         ParseObjectArray(pipelines, "/pipelines", output.pipelines, ParsePipeline, diagnostic) &&
         ParseObjectArray(
             messages, "/messages", output.messages,
             [&output](yyjson_val* value, std::string_view pointer, MessageIr& message,
                       CompileDiagnostic& item_diagnostic) {
               if (output.schema_version == "0.10"
                   || output.schema_version == "0.11"
               ) {
                 return ParseTextMessage(value, pointer, message, item_diagnostic);
               }
               return ParseMessage(
                   value, pointer, output.schema_version != "0.1",
                   output.schema_version == "0.3" || output.schema_version == "0.4" ||
                       output.schema_version == "0.5" || output.schema_version == "0.6" ||
                       output.schema_version == "0.7" || output.schema_version == "0.8" ||
                       output.schema_version == "0.9",
                   output.schema_version == "0.6" || output.schema_version == "0.7" ||
                       output.schema_version == "0.8" || output.schema_version == "0.9",
                   output.schema_version == "0.4" || output.schema_version == "0.5" ||
                       output.schema_version == "0.6" || output.schema_version == "0.7" ||
                       output.schema_version == "0.8" || output.schema_version == "0.9",
                   output.schema_version == "0.5" || output.schema_version == "0.6" ||
                       output.schema_version == "0.7" || output.schema_version == "0.8" ||
                       output.schema_version == "0.9",
                   output.schema_version == "0.7" || output.schema_version == "0.8" ||
                       output.schema_version == "0.9",
                   output.schema_version == "0.8" || output.schema_version == "0.9", message,
                   item_diagnostic);
             },
             diagnostic);
}

}  // namespace pae::config_compiler::compiler_internal
