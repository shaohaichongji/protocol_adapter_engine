# 离线 JSON 语料与 yyjson 检查

只做选型对照的 RapidJSON 与 nlohmann 适配器、联网下载和旧 spike 预设已退役。使用已有 yyjson 供应包；[原始选型结果](results/README.md)、依赖锁和语料原样保留。历史命令对应旧版本。

在仓库根为专项验证使用独立目录，避免改变常用构建缓存：

```powershell
cmake --preset windows-v143-sdk-tests -B build/json-corpus -DPAE_TEST_JSON_CORPUS=ON
cmake --build build/json-corpus --config Release --target pae_json_number_token_corpus pae_json_spike_yyjson --parallel 2 -- /nr:false
ctest --test-dir build/json-corpus -C Release -R '^pae_json_' --output-on-failure
```

只在测试构建中选择该开关。它扩展离线验证，不改变 PAE 允许的输入或资源预算。
