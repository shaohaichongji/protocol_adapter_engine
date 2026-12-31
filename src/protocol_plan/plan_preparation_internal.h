#pragma once

#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

#include "plan_builder.h"
#include "plan_draft_internal.h"

namespace pae::protocol_plan::builder_internal {

// 消息校验和冻结都必须在收窄长度前检查平台表示范围。
inline bool ToSize(std::uint64_t value, std::size_t& output) noexcept {
  if (value > (std::numeric_limits<std::size_t>::max)()) {
    return false;
  }
  output = static_cast<std::size_t>(value);
  return true;
}

inline PlanBuildResult Reject(PlanBuildError code, std::size_t framing_index = kInvalidPlanBuildIndex,
                       std::size_t pipeline_index = kInvalidPlanBuildIndex,
                       std::size_t message_index = kInvalidPlanBuildIndex,
                       std::size_t matcher_index = kInvalidPlanBuildIndex,
                       std::size_t field_index = kInvalidPlanBuildIndex) noexcept {
  return PlanBuildResult::Failure(PlanBuildDiagnostic{code, framing_index, pipeline_index,
                                                      message_index, matcher_index, field_index});
}

// 返回诊断时停止构建，只有全部检查通过才能使用输出。
std::optional<PlanBuildResult> ValidateAndPrepare(
    const detail::PlanDraftData& draft, const ResourceProfileLimits* limits,
    ResourceRequirements& actual_requirements,
    ExecutionResourceLayout& execution_resource_layout,
    std::vector<detail::PreparedMessageExecutionPlan>& message_execution_plans,
    std::vector<detail::PreparedPipelineExecutionPlan>& pipeline_execution_plans);

bool EstimatePreparedPlanMemory(
    const detail::PlanDraftData& draft,
    const std::vector<detail::PreparedMessageExecutionPlan>& message_execution_plans,
    const std::vector<detail::PreparedPipelineExecutionPlan>& pipeline_execution_plans,
    std::size_t limit_bytes, PlanMemoryReport& output) noexcept;

}  // namespace pae::protocol_plan::builder_internal
