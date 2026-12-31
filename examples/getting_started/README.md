# 最小公开 API 入门程序

这是首次接触 PAE 时建议运行的最小 C++20 消费程序。它只 include `pae/compiler.h`、
`pae/codec.h`，只链接已安装 SDK 的 `PAE::pae`，不引用仓库 `src/**` 私有接口，也不把通信、
重试或设备生命周期放进 PAE。

程序复用公开 canonical 配置
[`synthetic_stream_framing_slice.pae.json`](../config/synthetic_stream_framing_slice.pae.json) 的第一个
Pipeline：`fixed_rx`。它完成一条很小的闭环：

1. 读取严格 JSON 配置并调用 `CompileProtocolJson()`；
2. 从冻结 metadata 核对 `fixed_rx`、`fixed_message`、`fixed_payload`；
3. Decode 手写字节 `AA 00 07`，得到 `fixed_payload=7`；
4. 把类型化 `UINT64 7` 交给 Encode，得到同一手写预期 `AA 00 07`。

这里的 `0.9` 是所用配置的 Schema 能力版本，不是学习路线编号。示例没有用 Encode 的输出生成
Decode 预期，因此不是只做往返自洽。

## Windows：从 SDK 包根目录运行

先进入 `sdk/candidate/Release/`（或单配置安装前缀），构建目录放在包外。这里示范 Release：

```powershell
$PackageRoot = (Resolve-Path .).Path
$Build = Join-Path $env:TEMP 'pae-getting-started-release'
$Config = "$PackageRoot\examples\config\synthetic_stream_framing_slice.pae.json"
```

static/shared 安装包使用 `find_package`：

```powershell
cmake -S "$PackageRoot\examples\getting_started" -B $Build `
  -G "Visual Studio 18 2026" -A x64 -T "v143,version=14.44.35207" `
  "-DPAE_DIR=$PackageRoot/lib/cmake/PAE" "-DCMAKE_CONFIGURATION_TYPES=Release"
```

完成配置后构建并运行；`Release` 必须与当前二进制包配置一致：

```powershell
cmake --build $Build --config Release --target pae_getting_started -- /m:1
& "$Build\Release\pae_getting_started.exe" $Config
```

shared 包的 CMake 规则会把包内 `pae.dll` 复制到程序相邻目录。工具链、配置和 CRT 要求见包内 `docs/sdk/README.md`；不要混用旧版 Lab 或另一种配置的 DLL。

预期最后五行：

```text
CONFIG schema=0.9 protocol=synthetic_stream_framing
PIPELINE id=fixed_rx message=fixed_message
DECODE frame=AA 00 07 field=fixed_payload value=7
ENCODE value=7 frame=AA 00 07
GETTING_STARTED_BINARY_PASS
```

## 生命周期边界

- `ProtocolDescription`、`PipelineDescription` 等字符串视图借用 `CompiledProtocol`，移动、替换或销毁
  owner 后重新查询，不保存旧 view。
- `DecodedRecordView`/`DecodedFieldView` 借用 `CompleteRecordCodec`；下一次受保护的 Decode/Encode、
  移动或销毁 Codec 会使旧 view 失效。BYTES 字段还会借用未修改的输入字节。
- Encode 的 output buffer 归调用者所有；仅在 `status==OK` 时使用 `bytes_written` 范围。失败时即使
  buffer 被改写也不是可交付报文。
- Pipeline 的 `direction_id` 是配置的协议方向。本例的 `fixed_rx` 名称不意味着所有 Pipeline 都只能
  Decode；是否可执行 Decode/Encode 应查询 `PipelineMessageExecution()`。

完整学习路线见含 YAML 前端的 `examples/learning_workbench/`；若只使用严格 JSON，可继续阅读 `examples/sdk_consumer/`。
