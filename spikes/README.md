# 历史实验和独立检查

这些目录不参与默认 SDK 或 Lab 的运行。新开发从[学习工作台](../examples/learning_workbench/README.md)开始。

- [JSON](json_parser/README.md)：只保留当前 yyjson、数字 Token、语料清单及负例门禁。可选测试，不会下载其他解析器。
- [YAML](yaml_frontend/README.md)：保留正式测试所需的两份合成夹具、独立 rapidyaml 资源验证。旧 libyaml 入口已退役。
- [精确算术](decimal_arithmetic/README.md)：独有的手算向量和全宽不变量仍可独立复现；不作为正式协议实现。
