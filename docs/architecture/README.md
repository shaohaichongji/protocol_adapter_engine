# 从一份配置到一帧数据

从 [工作台 main.cpp](../../examples/learning_workbench/main.cpp) 的 `main` 开始。下表按调用方向阅读，不要求宿主包含任何内部头。

| 要回答的问题 | 首先看 | 再看 |
| --- | --- | --- |
| 文件如何进入编译器？ | `Load` → [LoadProtocolFile](../../src/config_frontend_yaml/protocol_loader.cpp) | [严格 JSON 入口](../../src/public_api/compiler.cpp)，格式由调用方显式选择 |
| 编译时解决什么？ | [结构](../../src/config_compiler/schema_parser.cpp) → [领域校验](../../src/config_compiler/domain_validation.cpp) → [资源预算](../../src/config_compiler/resource_budget.cpp) | [计划装配](../../src/config_compiler/plan_assembly.cpp) → [验证](../../src/protocol_plan/plan_validation.cpp) → [布局](../../src/protocol_plan/plan_layout.cpp) → [冻结](../../src/protocol_plan/plan_builder.cpp) |
| 为什么换协议要重新绑定？ | `Binary`、`Text` → [按 ID 绑定](../../src/public_api/binding.cpp) | [编译产物所有权](../../src/public_api/compiled_state_internal.h)，同名不代表同一份计划 |
| 如何读写完整帧？ | `Decode`、`Encode` → [公开 Codec](../../src/public_api/codec.cpp) | [完整记录流程](../../src/protocol_core/complete_record_codec.cpp)、[候选匹配](../../src/protocol_core/record_match.cpp)、[字段处理](../../src/protocol_core/record_fields.cpp) |
| 半包和回调由谁管？ | `Stream`、`Receive` → [公开 Host](../../src/public_api/host_endpoint.cpp) | [切帧](../../src/public_api/stream_framer.cpp)、[STOP 后的后缀](../../examples/host_endpoint/README.md) |

配置和预算在准备阶段处理；已冻结的计划可以被引用。每个执行对象的工作区、每条逻辑流的进度和回调内借用的字节有自己的生命周期，不能因为共享计划而混用。若宿主已提供完整记录，可直接使用 Codec，无须先接 Framer 或 Host。

新工程只消费 [公开约定](../contracts/README.md)。旧的 `src/host_endpoint/` 仍服务内部验证和 Lab 路线，不是第二套公开接口；旧 Qt Lab 不进入 SDK 的依赖。设备、网络、重试及业务成功由宿主判断。
