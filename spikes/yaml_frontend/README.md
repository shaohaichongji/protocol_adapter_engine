# YAML 合成夹具和资源探针

- `fixtures/` 中的 CRC 与 ASCII 配置仍由 [YAML 测试](../../tests/config_frontend_yaml/frontend_tests.cpp)直接读取，不移动或删除。
- `resource_probe/` 保留独立 rapidyaml 资源实验；其边界和旧 libyaml 对照见[验证记录](../../docs/engineering/yaml-parser-resource-validation-20260926.md)。
- 不再保留依赖旧 libyaml 下载目录的试验程序和脚本。正式前端使用 [src/config_frontend_yaml](../../src/config_frontend_yaml/)，公开使用方式见 [SDK](../../docs/sdk/README.md)。
