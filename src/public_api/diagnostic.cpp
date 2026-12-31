#include "pae/diagnostic.h"

namespace pae {
namespace {

Diagnostic Make(std::string_view stage, std::string_view code, std::string_view text) noexcept {
  Diagnostic result;
  result.stage = stage;
  result.code = code;
  result.description = text;
  return result;
}

// 直接列出各层错误，避免序号对齐或从日志文本猜测错误类型。
Diagnostic CodecIssue(HostAction action, CodecStatus status) noexcept {
  const auto stage = action == HostAction::DECODE ? "decode" : "encode";
  switch (status) {
    case CodecStatus::OK:
      return Make(stage, "OK", "编解码成功");
    case CodecStatus::INVALID_ARGUMENT:
      return Make(stage, "INVALID_ARGUMENT", "调用参数无效");
    case CodecStatus::INVALID_COMPILED_PROTOCOL:
      return Make(stage, "INVALID_COMPILED_PROTOCOL", "协议尚未编译或已被移走");
    case CodecStatus::RESOURCE_LIMIT_EXCEEDED:
      return Make(stage, "RESOURCE_LIMIT_EXCEEDED", "执行超过资源预算");
    case CodecStatus::ALLOCATION_FAILED:
      return Make(stage, "ALLOCATION_FAILED", "执行工作区分配失败");
    case CodecStatus::WORKSPACE_BUSY:
      return Make(stage, "WORKSPACE_BUSY", "当前执行工作区正忙");
    case CodecStatus::INPUT_VALUES_TOO_MANY:
      return Make(stage, "INPUT_VALUES_TOO_MANY", "输入字段数量超限");
    case CodecStatus::UNKNOWN_MESSAGE:
      return Make(stage, "UNKNOWN_MESSAGE", "找不到匹配的消息");
    case CodecStatus::AMBIGUOUS_MESSAGE:
      return Make(stage, "AMBIGUOUS_MESSAGE", "有多个消息满足匹配条件");
    case CodecStatus::OUTPUT_SLOTS_TOO_SMALL:
      return Make(stage, "OUTPUT_SLOTS_TOO_SMALL", "输出字段槽不足");
    case CodecStatus::INTEGRITY_FAILED:
      return Make(stage, "INTEGRITY_FAILED", "报文校验不通过");
    case CodecStatus::MESSAGE_NOT_ALLOWED:
      return Make(stage, "MESSAGE_NOT_ALLOWED", "该通道不允许此消息");
    case CodecStatus::FIELD_REFERENCE_MISMATCH:
      return Make(stage, "FIELD_REFERENCE_MISMATCH", "字段不属于本次消息");
    case CodecStatus::DUPLICATE_FIELD:
      return Make(stage, "DUPLICATE_FIELD", "同一字段重复赋值");
    case CodecStatus::MISSING_FIELD:
      return Make(stage, "MISSING_FIELD", "缺少必填字段");
    case CodecStatus::TYPE_MISMATCH:
      return Make(stage, "TYPE_MISMATCH", "字段类型与值不匹配");
    case CodecStatus::VALUE_NOT_REPRESENTABLE:
      return Make(stage, "VALUE_NOT_REPRESENTABLE", "字段无法表示此数值");
    case CodecStatus::BYTES_LENGTH_MISMATCH:
      return Make(stage, "BYTES_LENGTH_MISMATCH", "字节串长度与字段不匹配");
    case CodecStatus::UNKNOWN_ENUM_VALUE:
      return Make(stage, "UNKNOWN_ENUM_VALUE", "枚举原值无对应项");
    case CodecStatus::ENUM_REFERENCE_MISMATCH:
      return Make(stage, "ENUM_REFERENCE_MISMATCH", "枚举项不属于此字段");
    case CodecStatus::CONSTANT_FIELD_OVERRIDE:
      return Make(stage, "CONSTANT_FIELD_OVERRIDE", "常量字段不能手动赋值");
    case CodecStatus::INPUT_OUTPUT_OVERLAP:
      return Make(stage, "INPUT_OUTPUT_OVERLAP", "输入与输出缓冲区重叠");
    case CodecStatus::BUFFER_TOO_SMALL:
      return Make(stage, "BUFFER_TOO_SMALL", "输出缓冲区不足");
    case CodecStatus::FINAL_REVIEW_FAILED:
      return Make(stage, "FINAL_REVIEW_FAILED", "组包结果未通过最终复核");
    case CodecStatus::ASCII_CHARACTER_NOT_ALLOWED:
      return Make(stage, "ASCII_CHARACTER_NOT_ALLOWED", "字段包含不允许的文本字符");
    case CodecStatus::ASCII_TERMINATOR_CONFLICT:
      return Make(stage, "ASCII_TERMINATOR_CONFLICT", "文本内容与结束符冲突");
    case CodecStatus::OPERATION_NOT_SUPPORTED:
      return Make(stage, "OPERATION_NOT_SUPPORTED", "该方向不支持此操作");
    case CodecStatus::COMPUTED_FIELD_OVERRIDE:
      return Make(stage, "COMPUTED_FIELD_OVERRIDE", "计算字段不能手动赋值");
    case CodecStatus::LENGTH_MISMATCH:
      return Make(stage, "LENGTH_MISMATCH", "报文长度不匹配");
    case CodecStatus::INTERNAL_ERROR:
      return Make(stage, "INTERNAL_ERROR", "编解码发生内部错误");
  }
  return Make(stage, "UNKNOWN", "未知编解码状态");
}

Diagnostic ChannelIssue(HostStatus status) noexcept {
  const auto stage = status == HostStatus::CALLBACK_FAILED ? "delivery" : "lifecycle";
  switch (status) {
    case HostStatus::OK:
      return Make(stage, "OK", "通道调用成功");
    case HostStatus::INVALID_ARGUMENT:
      return Make(stage, "INVALID_ARGUMENT", "调用参数无效");
    case HostStatus::INVALID_COMPILED_PROTOCOL:
      return Make(stage, "INVALID_COMPILED_PROTOCOL", "协议尚未编译或已被移走");
    case HostStatus::INVALID_BINDING:
      return Make(stage, "INVALID_BINDING", "通道绑定无效");
    case HostStatus::DUPLICATE_BINDING:
      return Make(stage, "DUPLICATE_BINDING", "通道绑定重复");
    case HostStatus::RESOURCE_LIMIT_EXCEEDED:
      return Make(stage, "RESOURCE_LIMIT_EXCEEDED", "通道资源预算不足");
    case HostStatus::ALLOCATION_FAILED:
      return Make(stage, "ALLOCATION_FAILED", "创建通道时内存不足");
    case HostStatus::WORKSPACE_BUSY:
      return Make(stage, "WORKSPACE_BUSY", "通道工作区正忙");
    case HostStatus::REENTRANT_CALL:
      return Make(stage, "REENTRANT_CALL", "回调中不允许重入");
    case HostStatus::EXPIRED_HANDLE:
      return Make(stage, "EXPIRED_HANDLE", "所属宿主已销毁");
    case HostStatus::FOREIGN_HANDLE:
      return Make(stage, "FOREIGN_HANDLE", "句柄属于另一个宿主");
    case HostStatus::STALE_HANDLE:
      return Make(stage, "STALE_HANDLE", "通道已重置，请重新查找句柄");
    case HostStatus::WRONG_ACTION:
      return Make(stage, "WRONG_ACTION", "收发动作与绑定不匹配");
    case HostStatus::WRONG_INPUT_KIND:
      return Make(stage, "WRONG_INPUT_KIND", "输入方式与通道不匹配");
    case HostStatus::RESET_REQUIRED:
      return Make(stage, "RESET_REQUIRED", "通道需要复位");
    case HostStatus::GENERATION_EXHAUSTED:
      return Make(stage, "GENERATION_EXHAUSTED", "通道代次已耗尽");
    case HostStatus::CODEC_FAILED:
      return Make(stage, "CODEC_FAILED", "本次调用有编解码失败");
    case HostStatus::FRAMING_FAILED:
      return Make(stage, "FRAMING_FAILED", "切帧未完成");
    case HostStatus::CALLBACK_FAILED:
      return Make(stage, "CALLBACK_FAILED", "应用回调未正常返回");
    case HostStatus::INTERNAL_ERROR:
      return Make(stage, "INTERNAL_ERROR", "通道内部错误");
  }
  return Make(stage, "UNKNOWN", "未知通道状态");
}

}  // namespace

Diagnostic DescribeFailure(const CompileDiagnostic& failure) noexcept {
  constexpr auto stage = "compile";
  switch (failure.code) {
    case CompileError::NONE:
      return Make(stage, "NONE", "没有协议错误");
    case CompileError::EMPTY_INPUT:
      return Make(stage, "EMPTY_INPUT", "配置内容为空");
    case CompileError::INPUT_LIMIT_EXCEEDED:
      return Make(stage, "INPUT_LIMIT_EXCEEDED", "配置超过输入容量");
    case CompileError::UTF8_BOM_NOT_ALLOWED:
      return Make(stage, "UTF8_BOM_NOT_ALLOWED", "严格 JSON 不允许 UTF-8 BOM");
    case CompileError::INVALID_UTF8:
      return Make(stage, "INVALID_UTF8", "配置不是有效的 UTF-8");
    case CompileError::INVALID_UNICODE_ESCAPE:
      return Make(stage, "INVALID_UNICODE_ESCAPE", "Unicode 转义不合法");
    case CompileError::NESTING_DEPTH_LIMIT_EXCEEDED:
      return Make(stage, "NESTING_DEPTH_LIMIT_EXCEEDED", "配置嵌套过深");
    case CompileError::JSON_SYNTAX_ERROR:
      return Make(stage, "JSON_SYNTAX_ERROR", "JSON 语法不正确");
    case CompileError::JSON_ALLOCATION_FAILED:
      return Make(stage, "JSON_ALLOCATION_FAILED", "JSON 解析内存不足");
    case CompileError::JSON_PARSER_MEMORY_LIMIT_EXCEEDED:
      return Make(stage, "JSON_PARSER_MEMORY_LIMIT_EXCEEDED", "JSON 解析超出内存预算");
    case CompileError::JSON_NODE_LIMIT_EXCEEDED:
      return Make(stage, "JSON_NODE_LIMIT_EXCEEDED", "配置节点过多");
    case CompileError::OBJECT_MEMBER_LIMIT_EXCEEDED:
      return Make(stage, "OBJECT_MEMBER_LIMIT_EXCEEDED", "对象成员过多");
    case CompileError::ARRAY_ELEMENT_LIMIT_EXCEEDED:
      return Make(stage, "ARRAY_ELEMENT_LIMIT_EXCEEDED", "数组内容过多");
    case CompileError::STRING_LIMIT_EXCEEDED:
      return Make(stage, "STRING_LIMIT_EXCEEDED", "字符串长度超过限制");
    case CompileError::DECODED_STRING_BUDGET_EXCEEDED:
      return Make(stage, "DECODED_STRING_BUDGET_EXCEEDED", "解码后字符串总量超限");
    case CompileError::NUMBER_TOKEN_LIMIT_EXCEEDED:
      return Make(stage, "NUMBER_TOKEN_LIMIT_EXCEEDED", "数字文本过长");
    case CompileError::DUPLICATE_KEY:
      return Make(stage, "DUPLICATE_KEY", "同一对象的键不能重复");
    case CompileError::ROOT_MUST_BE_OBJECT:
      return Make(stage, "ROOT_MUST_BE_OBJECT", "协议根节点必须为对象");
    case CompileError::MISSING_PROPERTY:
      return Make(stage, "MISSING_PROPERTY", "缺少必需字段");
    case CompileError::UNKNOWN_PROPERTY:
      return Make(stage, "UNKNOWN_PROPERTY", "该版本不支持此字段");
    case CompileError::TYPE_MISMATCH:
      return Make(stage, "TYPE_MISMATCH", "配置值类型不匹配");
    case CompileError::INVALID_STRING_LENGTH:
      return Make(stage, "INVALID_STRING_LENGTH", "字符串长度不满足约束");
    case CompileError::INVALID_ID:
      return Make(stage, "INVALID_ID", "标识符格式不正确");
    case CompileError::INVALID_ENUM_VALUE:
      return Make(stage, "INVALID_ENUM_VALUE", "枚举选项无效");
    case CompileError::INTEGER_NOT_EXACT:
      return Make(stage, "INTEGER_NOT_EXACT", "整数不能被精确表示");
    case CompileError::INTEGER_OUT_OF_RANGE:
      return Make(stage, "INTEGER_OUT_OF_RANGE", "整数超出范围");
    case CompileError::INVALID_HEX_BYTES:
      return Make(stage, "INVALID_HEX_BYTES", "十六进制字节格式不正确");
    case CompileError::EMPTY_ARRAY:
      return Make(stage, "EMPTY_ARRAY", "数组不能为空");
    case CompileError::UNSUPPORTED_FEATURE:
      return Make(stage, "UNSUPPORTED_FEATURE", "当前版本不支持该能力");
    case CompileError::DUPLICATE_ID:
      return Make(stage, "DUPLICATE_ID", "标识符重复");
    case CompileError::DUPLICATE_REFERENCE:
      return Make(stage, "DUPLICATE_REFERENCE", "重复引用");
    case CompileError::UNKNOWN_REFERENCE:
      return Make(stage, "UNKNOWN_REFERENCE", "找不到被引用的标识符");
    case CompileError::DIRECTION_MISMATCH:
      return Make(stage, "DIRECTION_MISMATCH", "收发方向不匹配");
    case CompileError::FIELD_OUT_OF_BOUNDS:
      return Make(stage, "FIELD_OUT_OF_BOUNDS", "字段超出报文边界");
    case CompileError::FIELD_OVERLAP:
      return Make(stage, "FIELD_OVERLAP", "字段占用的字节或位重叠");
    case CompileError::FRAME_NOT_FULLY_DEFINED:
      return Make(stage, "FRAME_NOT_FULLY_DEFINED", "报文中有字节没有定义");
    case CompileError::VALUE_NOT_REPRESENTABLE:
      return Make(stage, "VALUE_NOT_REPRESENTABLE", "字段无法表示此数值");
    case CompileError::MATCHER_OUT_OF_BOUNDS:
      return Make(stage, "MATCHER_OUT_OF_BOUNDS", "匹配条件超出报文边界");
    case CompileError::MATCHER_CONFLICT:
      return Make(stage, "MATCHER_CONFLICT", "匹配条件互相冲突");
    case CompileError::INTEGRITY_RANGE_OUT_OF_BOUNDS:
      return Make(stage, "INTEGRITY_RANGE_OUT_OF_BOUNDS", "校验范围超出报文");
    case CompileError::INTEGRITY_STORAGE_OUT_OF_BOUNDS:
      return Make(stage, "INTEGRITY_STORAGE_OUT_OF_BOUNDS", "校验值存储位置超出报文");
    case CompileError::INTEGRITY_SELF_INCLUDED:
      return Make(stage, "INTEGRITY_SELF_INCLUDED", "校验范围包含校验值本身");
    case CompileError::INTEGRITY_STORAGE_CONFLICT:
      return Make(stage, "INTEGRITY_STORAGE_CONFLICT", "校验值与其他字段重叠");
    case CompileError::AMBIGUOUS_MATCHER:
      return Make(stage, "AMBIGUOUS_MATCHER", "匹配规则存在歧义");
    case CompileError::RESOURCE_LIMIT_EXCEEDED:
      return Make(stage, "RESOURCE_LIMIT_EXCEEDED", "协议超过资源预算");
    case CompileError::COMPILER_ALLOCATION_FAILED:
      return Make(stage, "COMPILER_ALLOCATION_FAILED", "编译时内存分配失败");
    case CompileError::INTERNAL_CONTRACT_VIOLATION:
      return Make(stage, "INTERNAL_CONTRACT_VIOLATION", "内部编译结果不符合约束");
    case CompileError::ASCII_LITERAL_INVALID:
      return Make(stage, "ASCII_LITERAL_INVALID", "文本常量不合法");
    case CompileError::ASCII_CONTROL_BYTE_INVALID:
      return Make(stage, "ASCII_CONTROL_BYTE_INVALID", "文本控制字符不合法");
    case CompileError::ASCII_FIELD_LENGTH_INVALID:
      return Make(stage, "ASCII_FIELD_LENGTH_INVALID", "文本字段长度不合法");
    case CompileError::ASCII_FIELD_REFERENCE_INVALID:
      return Make(stage, "ASCII_FIELD_REFERENCE_INVALID", "文本字段引用无效");
    case CompileError::ASCII_FIELD_BOUNDARY_AMBIGUOUS:
      return Make(stage, "ASCII_FIELD_BOUNDARY_AMBIGUOUS", "无法确定文本字段边界");
    case CompileError::ASCII_TEMPLATE_EMPTY:
      return Make(stage, "ASCII_TEMPLATE_EMPTY", "文本模板不能为空");
    case CompileError::ASCII_STREAM_TERMINATOR_INVALID:
      return Make(stage, "ASCII_STREAM_TERMINATOR_INVALID", "流式文本结束符无效");
    case CompileError::ASCII_STREAM_BOUNDARY_UNPROVEN:
      return Make(stage, "ASCII_STREAM_BOUNDARY_UNPROVEN", "无法确认文本帧边界");
    case CompileError::ASCII_STREAM_PROFILE_MISMATCH:
      return Make(stage, "ASCII_STREAM_PROFILE_MISMATCH", "文本流与切帧规则不一致");
  }
  return Make(stage, "UNKNOWN", "未知编译错误");
}

std::optional<Diagnostic> DescribeFailure(const DecodeResult& result) noexcept {
  if (result.status == CodecStatus::OK) return std::nullopt;

  auto issue = CodecIssue(HostAction::DECODE, result.status);
  issue.message_index = result.matched_message_index;
  issue.field_flat_index = result.failed_field_flat_index;
  return issue;
}

std::optional<Diagnostic> DescribeFailure(const EncodeResult& result,
                                          std::size_t requested_message) noexcept {
  if (result.status == CodecStatus::OK) return std::nullopt;

  auto issue = CodecIssue(HostAction::ENCODE, result.status);
  if (requested_message != kNoHostMessageIndex) issue.message_index = requested_message;
  issue.field_flat_index = result.failed_field_flat_index;
  return issue;
}

std::optional<Diagnostic> DescribeFailure(const StreamSubmitResult& result) noexcept {
  constexpr auto stage = "framing";
  if (result.status == StreamFramerStatus::OK) {
    // 成功消费输入与“收到的每一帧都合法”是两件事。半包等待不属于错误。
    if (result.last_issue == StreamFramingIssue::MALFORMED_LENGTH) {
      return Make(stage, "MALFORMED_LENGTH", "帧长字段无效");
    }
    if (result.last_issue == StreamFramingIssue::RECORD_TOO_LONG) {
      return Make(stage, "RECORD_TOO_LONG", "候选报文过长");
    }
    return std::nullopt;
  }
  switch (result.status) {
    case StreamFramerStatus::OK:
      return Make(stage, "OK", "切帧正常");
    case StreamFramerStatus::INVALID_ARGUMENT:
      return Make(stage, "INVALID_ARGUMENT", "输入参数无效");
    case StreamFramerStatus::INVALID_COMPILED_PROTOCOL:
      return Make(stage, "INVALID_COMPILED_PROTOCOL", "协议尚未编译或已被移走");
    case StreamFramerStatus::PIPELINE_OUT_OF_RANGE:
      return Make(stage, "PIPELINE_OUT_OF_RANGE", "通道下标越界");
    case StreamFramerStatus::INPUT_KIND_NOT_STREAM:
      return Make(stage, "INPUT_KIND_NOT_STREAM", "该通道只接收完整报文");
    case StreamFramerStatus::RESOURCE_LIMIT_EXCEEDED:
      return Make(stage, "RESOURCE_LIMIT_EXCEEDED", "切帧超出资源预算");
    case StreamFramerStatus::ALLOCATION_FAILED:
      return Make(stage, "ALLOCATION_FAILED", "创建切帧工作区失败");
    case StreamFramerStatus::WORKSPACE_BUSY:
      return Make(stage, "WORKSPACE_BUSY", "切帧工作区正忙");
    case StreamFramerStatus::REENTRANT_CALL:
      return Make(stage, "REENTRANT_CALL", "切帧回调中不允许重入");
    case StreamFramerStatus::INTERNAL_ERROR:
      return Make(stage, "INTERNAL_ERROR", "切帧内部错误");
  }
  return Make(stage, "UNKNOWN", "未知切帧状态");
}

std::optional<Diagnostic> DescribeFailure(const HostOperationResult& result,
                                          HostAction action) noexcept {
  // 【诊断 03】批次失败取最近一次失败，不用可能为 OK 的末帧结果覆盖它。
  if (result.status == HostStatus::CODEC_FAILED && result.last_codec_failure) {
    const auto& failure = *result.last_codec_failure;
    auto issue = CodecIssue(action, failure.status);
    issue.message_index = failure.message_index;
    issue.field_flat_index = failure.failed_field_flat_index;
    issue.candidate_index = failure.candidate_index;
    return issue;
  }
  if (result.status == HostStatus::FRAMING_FAILED || result.status == HostStatus::OK) {
    if (result.framing_attempted) {
      if (auto issue = DescribeFailure(result.framing)) return issue;
    }
    if (result.status == HostStatus::OK) return std::nullopt;
    return Make("framing", "FRAMING_FAILED", "切帧未完成");
  }
  return ChannelIssue(result.status);
}

}  // namespace pae
