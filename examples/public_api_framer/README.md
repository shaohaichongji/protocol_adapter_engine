# Public StreamFramer example

本示例是最小非 Lab 消费者，只 include `pae/compiler.h`、`pae/stream_framer.h`、
`pae/codec.h` 并链接 `PAE::pae`。`standalone/CMakeLists.txt` 以 `PAE_SOURCE_DIR` 引入源码树，关闭
Testing，静态链接，构建 target `pae_public_framer_external_consumer`；它不使用 `src/**` 私有头。

## 最短调用链

1. `CompileProtocolJson()` 得到 `CompiledProtocol`；
2. `QueryStreamFramingCapability(compiled, pipeline_index)` 确认该 Pipeline 有 stream framing 能力；
3. `CreateStreamFramer()` 创建绑定该 Pipeline/逻辑流的实例，同时创建共享同一 compiled state 的
   `CompleteRecordCodec`；
4. 调用一次 `Push()`；每个同步 `FrameSink` 候选在 callback 内只调用一次 `Decode()`。

候选形成不等于 Decode 成功，示例分别统计 `candidates`、`decode_calls` 和成功数。候选字节只在同步
`noexcept` callback 内有效；如需跨回调保存，调用者必须复制。`StreamSubmitResult::bytes_consumed`
之后的输入后缀仍由调用者持有并决定何时重提，Framer 不隐式缓存或循环排空。返回 `STOP` 时当前候选
已经交付，但不预读后缀，也不重放当前候选。空 `Push` 与 `Continue` 等价，每次只推进一次内部工作，
不会刷新、提交或丢弃半帧；需要清空流状态时显式调用 `Reset()`。

## 从仓库根运行（C++20，v143）

```powershell
cmake --preset windows-v143-examples
cmake --build --preset windows-v143-examples-release --target pae_public_framer_example
& ./build/windows-v143-examples/bin/Release/pae_public_framer_example.exe examples/config/synthetic_stream_framing_slice.pae.json
$LASTEXITCODE
```

应看到 `PUBLIC_FRAMER_CONSUMER_PASS candidates=2 decode_calls=2` 并以 0 退出。仅验证本机合成协议，不能推断真实业务、设备或网络结果。

旧版独立消费对照见[工程历史索引](../../docs/engineering/history-index-20260927.md)；不是本轮 SDK 或现场验收。
