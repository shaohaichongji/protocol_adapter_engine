# Serialized host endpoint binding example

本例使用[公开ASCII流式配置](../config/synthetic_ascii_stream_slice.pae.json)，将同一逻辑端点
`device`分别绑定Decode与Encode，并为Decode预建两条独立逻辑流。端点不是网络地址；
名字不决定动作。示例提交两条`ONLY\r\n`，按STOP返回的bytes_consumed续提准确后缀，
再用独立Encode-only动作得到手算期望`SEND\r\n`。不打开Socket、不建立线程、不自动转发。

## 调用与生命周期

1. 用 `CompileProtocolJson` 编译配置，遍历 `Pipeline()` 和 `Message()`，按 ID 找到
   `ascii_pipeline` 和 `encode_only` 的索引。索引只用于这份编译结果。
2. 用两个 `HostBindingSpec` 创建 `HostEndpoint`。通过 `Find` 的动作选择接收或发送，
   接收使用默认流。成功 Reset 后需重新 Find。所有操作串行，回调中禁止重入或销毁实例。
3. 每次业务回调返回 STOP。宿主按 `framing.bytes_consumed` 移动游标，有剩余输入就
   Push 后缀。输入用尽且 Observe 报告 `has_internal_work` 时才 Continue。
   Continue 等价于提交空输入，半包仍需后续字节。示例最多驱动 16 次，检查每步是否有进展。
4. Encode 使用消息索引，纯字面量消息无需字段值。回调内复制输出字节，最终核对两次
   Decode、输入全部消费、内部工作结束和完整的 `SEND\r\n`。

`status` 汇总整次操作，`codec_attempted` 为真时 `codec_status` 表示末次尝试。
混合批次可从 `last_codec_failure` 查看最近一次失败。候选数和正常返回的业务回调数
分别见 `framing.candidates_delivered` 和 `business_callbacks_returned`。

## 构建

在仓库根目录使用公共目标 `PAE::pae`，无需 Qt：

```powershell
cmake -S . -B out/build/windows-msvc-host-endpoint -G "Visual Studio 18 2026" -A x64 `
  -DPAE_BUILD_EXAMPLES=ON -DPAE_BUILD_LAB=OFF -DPAE_BUILD_TESTING=ON
cmake --build out/build/windows-msvc-host-endpoint --config Release --target pae_host_endpoint_example
out/build/windows-msvc-host-endpoint/examples/host_endpoint/Release/pae_host_endpoint_example.exe `
  examples/config/synthetic_ascii_stream_slice.pae.json
```

`HOST_ENDPOINT_EXAMPLE=PASS`仅证明离线合成宿主调用，不是网络、Linux、Golden、硬件或现场验收。
