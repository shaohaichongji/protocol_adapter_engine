# Public HostEndpoint example

本示例是最小非 Lab Host 消费者，只 include `pae/compiler.h`、
`pae/host_endpoint.h` 并链接 `PAE::pae`。`standalone/CMakeLists.txt` 通过 `PAE_SOURCE_DIR` 引入源码树，
关闭 Testing，静态链接，构建 target `pae_public_host_external_consumer`；它不使用 `src/**` 私有头，也不提供
Socket、串口、线程、重试或业务路由。

## 最短调用链

1. `CompileProtocolJson()` 得到 `CompiledProtocol`；
2. 以 `HostBindingSpec` 创建两个不可变 binding：相同 `endpoint_key="device"`，分别绑定
   `DECODE + pipeline 0` 和 `ENCODE + pipeline 0`；binding 不固定 Message；
3. `Find()` 分别取得 Decode 与 Encode `HostChannelHandle`；
4. 两次 `Push()` 组合 CRLF 分块，在同步 candidate observer 后向 business sink 交付一次成功 Decode；
5. `Reset(receive_handle)` 后旧 Handle 变为 stale，调用者重新 `Find()` 取得新代 Handle；
6. 使用同一 Encode Handle 调用两次 `Encode()`，分别以调用期 `message_index` 选择 Message 0 和 2。

Handle 是非拥有的 scope/channel/generation 身份，不能保活 Host。candidate、Decode record/field 和
Encode bytes 只在当前同步 callback 内借用，需要持久化时必须在 callback 内复制。observer 或 business
callback 抛出异常时，Host 捕获异常并保留真实 `bytes_consumed` 与已发生回调计数，目标通道进入
`RESET_REQUIRED`；调用方副作用不会回滚。Encode callback 收到字节只表示本次同步输出交付，示例没有
Transport，因此不等于数据已通过网络或串口发送。

## 从仓库根运行（C++20，v143）

```powershell
cmake --preset windows-v143-examples
cmake --build --preset windows-v143-examples-release --target pae_public_host_example
& ./build/windows-v143-examples/bin/Release/pae_public_host_example.exe examples/config/synthetic_ascii_stream_slice.pae.json
$LASTEXITCODE
```

应看到 `PUBLIC_HOST_CONSUMER_PASS candidates=1 successes=3 greeting_bytes=8 literal_bytes=6` 并以 0 退出。仅验证本机合成协议，不能推断真实业务、设备或网络结果。

旧版独立消费对照见[工程历史索引](../../docs/engineering/history-index-20260927.md)；不是本轮 SDK 或现场验收。
