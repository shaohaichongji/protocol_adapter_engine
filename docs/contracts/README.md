# 当前合同怎么查

这里是索引，不复制另一份 Schema，也不把历史实验报告当成当前接口定义。库的实验版本见 [version.h](../../include/pae/version.h)，协议格式和版本语义以 [schema/](../../schema/README.md) 为准。

| 场景 | 权威入口 | 容易误解的边界 |
| --- | --- | --- |
| 加载与编译 | [文件加载](../../src/config_frontend_yaml/public/pae/protocol_loader.h)、[严格 JSON](../../include/pae/compiler.h)、[YAML 限制](../../schema/pae_yaml_profile_v0.1.md) | YAML 不是第二套领域编译器；读取失败、格式错误、语义校验失败分别定位 |
| 查询和绑定 | [描述](../../include/pae/protocol_description.h)、[Binding](../../include/pae/binding.h) | ID 只在当前冻结计划中绑定；重新编译后重新查找 |
| 编解码 | [Codec](../../include/pae/codec.h)、[执行语义](../../schema/protocol_plan_execution_semantics_v0.1.md) | 借用视图不跨调用缓存；长期保留用快照，注意额外复制开销 |
| 分块输入 | [Framer](../../include/pae/stream_framer.h)、[Host](../../include/pae/host_endpoint.h) | 候选帧、Decode 成功、回调返回和业务成功不同；按已消费字节继续，Reset 后重新查找通道 |
| 失败与诊断 | [诊断](../../include/pae/diagnostic.h)、[Loader 定位约定](../engineering/json_loader_diagnostic_contract_v0.1.md) | 看阶段、错误码和原始回执。批次最后一次成功不抹去中途失败；不要靠解析文案驱动逻辑 |

使用示例见[架构与调用链](../architecture/README.md)。ABI、工具链和 DLL 部署限制见 [SDK 说明](../sdk/README.md)。
