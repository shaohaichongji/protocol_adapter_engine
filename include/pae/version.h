#pragma once

#include <string_view>

#include "pae/export.h"

namespace pae {

inline constexpr std::string_view kPublicApiVersion = "0.2.0";

// 由实际加载的库返回。与头文件的编译期常量对比，尽早发现版本混用。
[[nodiscard]] PAE_API const char* LibraryVersion() noexcept;

// 0.2.0 是实验性 C++20 SDK；协议 Schema 版本与库版本分别演进。
// 仅表示编译器认识该版本，不保证具体配置一定有效或跨版本 ABI 兼容。
constexpr bool IsSchemaVersionSupported(std::string_view version) noexcept {
  return version == "0.1" || version == "0.2" || version == "0.3" || version == "0.4" ||
         version == "0.5" || version == "0.6" || version == "0.7" || version == "0.8" ||
         version == "0.9" || version == "0.10" || version == "0.11";
}

}  // namespace pae
