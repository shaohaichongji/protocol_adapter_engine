#pragma once

#include <optional>
#include <string_view>

#include "pae/compiler.h"
#include "pae/host_endpoint.h"

namespace pae {

// 【诊断 01】只有调用者要求解释时才归纳结果；热路径仍返回原始、细分的执行回执。
// stage/code 是程序判断依据，description 用于展示。三个字符串均指向静态常量。
// 下标只属于产生结果的冻结计划。未知就留空，不把 0 当成“未知”，也不猜测业务含义。
struct Diagnostic {
  std::string_view stage;
  std::string_view code;
  std::string_view description;
  std::optional<std::size_t> message_index;
  std::optional<std::size_t> field_flat_index;
  std::optional<std::size_t> candidate_index;
};

// 【诊断 02】成功时返回空。配置源位置、转换细节和资源用量仍从原回执读取。
[[nodiscard]] PAE_API Diagnostic DescribeFailure(const CompileDiagnostic& failure) noexcept;
[[nodiscard]] PAE_API std::optional<Diagnostic> DescribeFailure(const DecodeResult& result) noexcept;
[[nodiscard]] PAE_API std::optional<Diagnostic> DescribeFailure(
    const EncodeResult& result, std::size_t requested_message) noexcept;
[[nodiscard]] PAE_API std::optional<Diagnostic> DescribeFailure(
    const StreamSubmitResult& result) noexcept;
[[nodiscard]] PAE_API std::optional<Diagnostic> DescribeFailure(
    const HostOperationResult& result, HostAction action) noexcept;

}  // namespace pae
