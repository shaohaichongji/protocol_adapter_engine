#pragma once

namespace pae::public_api_internal::test_only {

using CodecEnteredHook = void (*)(void*) noexcept;

// 仅供测试目标在获取忙锁后、改写工作区前模拟重入。
void SetCodecEnteredHook(CodecEnteredHook hook, void* context) noexcept;

}  // namespace pae::public_api_internal::test_only
