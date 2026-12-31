#pragma once

#include <cstdint>

#include "pae/host_endpoint.h"

namespace pae::detail {

// 仅故障注入目标提供；正式库的通道身份令牌没有修改代次的入口。
class HostScopeToken final {
 public:
  static bool SetGeneration(HostEndpoint& host, const HostChannelHandle& handle,
                            std::uint64_t generation) noexcept;
};

}  // namespace pae::detail
