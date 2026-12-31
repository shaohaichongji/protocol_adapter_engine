# Public COMPLETE_RECORD Codec example

本示例是 最小公开消费者，只 include `pae/compiler.h`、`pae/codec.h`，并链接
`PAE::pae`。它不引用 `src/` 私有头，也不包含 Lab、Qt、Transport、Framer 或 Host 语义。

`main.cpp` 接受两个位置参数，顺序固定：

1. Binary 配置：`examples/config/synthetic_lab_exchange_slice.pae.json`；
2. ASCII 配置：`examples/config/synthetic_ascii_text_slice.pae.json`。

Binary 路径先从公开 metadata 取得 Pipeline/Message 关联，核对 Decode/Encode 可用性、字段逻辑类型、
`CALLER_INPUT` 来源和 `EXACT` 输出长度，再构造 typed values，执行 Encode 后 Decode。ASCII 路径同样
根据公开 metadata 准备 caller input 和输出 Buffer，不从 direction 字符串或私有 Plan 推断行为。

## 从仓库根运行（C++20，v143）

```powershell
cmake --preset windows-v143-examples
cmake --build --preset windows-v143-examples-release --target pae_public_codec_example
& ./build/windows-v143-examples/bin/Release/pae_public_codec_example.exe examples/config/synthetic_lab_exchange_slice.pae.json examples/config/synthetic_ascii_text_slice.pae.json
$LASTEXITCODE
```

应看到 `PUBLIC_CODEC_EXAMPLE gate=PASS` 并以 0 退出。仅验证本机合成协议，不能推断真实业务、设备或网络结果。

阶段 1B 的既有验证报告记录该 metadata 驱动示例在 Windows x64 Debug/Release 均通过：
[公开 Codec 验证](../../docs/engineering/pae-public-codec-slice-validation.md)、
[消费准备 metadata 验证](../../docs/engineering/pae-public-consumer-metadata-validation.md)。
这是限定工具链和合成配置范围内的结果，不代表独立 SDK/安装包、Lab 迁移、Linux、真实协议、硬件、
现场或生产验证完成。
