# PAE-P1～P3：独立 SDK 与学习工作台

2026-12-31，0.2.0 候选，人工验收、源码 Review 待完成。这里仅记录 PAE。本轮不引入外部总线、UI 框架、宿主业务、现场协议或网络收发。不是稳定 ABI 或生产认证。

## 先区分三个入口

| 你要做什么 | 从哪里开始 | 注意 |
|---|---|---|
| 只运行工作台 | 仓库根 `sdk/candidate/Release/bin/pae_learning_workbench.exe` | 不用设备，双击窗口会很快关闭，建议从 PowerShell 启动 |
| 接入 C++20 工程 | [安装说明](../sdk/README.md) | 用 Release 或 Debug **其中一个**前缀，不能混用 |
| 复核原 Lab | [历史体验包](../../deliverables/README.md) | v142 / Qt 5.13。保留旧体验，未替换其中的 DLL 或启动界面 |

候选目录与本地验证记录忽略入库；干净检出只有源代码和构建规则。没有自动生成或晋升 `sdk/current` 的操作。候选根 `manifest.json` 记录基线提交、工作树状态、源输入摘要，以及两套文件的相对路径、大小和 SHA-256。基线不是包含本次改动的提交，清单也不是数字签名。

本轮收口另见[整理与定向验证](pae-repository-cleanup-20261231.md)。先前验证的候选按其原清单识别，不以整理后 Git HEAD 代替构建身份。新的编译字符集处理只对整理后的源码生效。

## 工程地图

| 位置 | 用途和边界 |
|---|---|
| `include/pae`、`src/public_api` | 面向宿主的编译、描述、绑定、执行、Host 和诊断；私有头不随包发布 |
| `src/config_frontend_yaml` | 可选作者入口：显式选择 YAML 或 JSON，给出原文位置，不会在失败后猜格式重试 |
| `src/config_compiler` | 读取严格 JSON、解析配置、检查语义和预算，再装配执行计划 |
| `src/protocol_plan` | 验证、布局计算与冻结。下标只在对应计划内有效 |
| `src/protocol_core`、`src/protocol_framing` | 完整记录的匹配、字段转换、完整性检查与流式切帧 |
| `src/host_endpoint` | 内部 Session 等旧调用仍在，不属于公开 SDK。新接入走公开 HostEndpoint |
| `schema`、`examples` | 版本规则、受限 YAML 规范、公开合成用例。首选 [学习工作台](../../examples/learning_workbench/README.md) |
| `tests`、`tools` | 断言、注入、资源和并发验证；一致性工具与旧 Lab 不是 SDK 运行依赖 |
| `cmake`、`scripts`、`third_party` | 目标、安装、候选导出和锁定依赖。旧脚本只说明原交付，不作为新入口 |
| `spikes`、`out`、`build` | 旧实验、历史构建与本轮隔离生成目录；不可跨工具链复用缓存 |
| `docs`、`deliverables` | 正式说明、历史记录与本机交付证据。历史报告中的“当前”按原日期理解 |

## 如何构建

在仓库根用支持 VS 18 2026 的 CMake 和 MSVC v143 14.44.35207。SDK 默认打开 `BUILD_SHARED_LIBS` 和 `PAE_ENABLE_YAML`，关闭 `PAE_BUILD_TESTING`、`PAE_BUILD_EXAMPLES`、`PAE_BUILD_TOOLS` 和 `PAE_BUILD_LAB`。测试会带上离线一致性工具；Lab 在另一条 v142 路线上配置。

```powershell
cmake --preset windows-v143-sdk
cmake --build --preset windows-v143-sdk-release
cmake --build --preset windows-v143-sdk-debug
```

- [VS Code 工作空间](../../PAE.code-workspace) 默认不自动配置。在终端菜单的“运行任务”中先执行对应的“配置”任务。学习案例先用“PAE：配置学习案例”，随后选择 Release 或 Debug 的调试入口。CMake Tools 选择相同预设后提供编译参数。
- [学习路线](../../examples/learning_workbench/docs/阅读路线.md) 和 [字段说明](../../examples/learning_workbench/docs/配置字段说明.md) 解释如何逐步读取公开示例；[覆盖表](../../examples/learning_workbench/docs/能力覆盖表.md) 说明未演示项。工作台不代替测试。
- 纯 JSON 静态库可在独立目录配置：`cmake --preset windows-v143-sdk -B build/local-json -DBUILD_SHARED_LIBS=OFF -DPAE_ENABLE_YAML=OFF`。使用 `cmake --build build/local-json --config Release`，再以 `cmake --install build/local-json --config Release --prefix build/local-json-sdk` 安装。此包没有 YAML 头、目标或文件加载器，请直接使用 `CompileProtocolJson` 和 `examples/getting_started`。
- 旧 Lab 的 `windows-v142-legacy-lab` 固定原工具链，仅维持独立旧入口，不能从该构建树导出 0.2.0。旧实验开关不作为新版功能裁剪保证。新版按配置声明的 Schema 做准入；不需要 consumer 定义版本宏。

## 测试与候选导出

下面是重建方法，不是要求在验收时再跑一遍。先用独立测试树验证，再在新工作目录中导出。正式 DLL 不链接测试静态库；启用测试时，故障注入使用独立 `pae_api_instrumented` 目标。

```powershell
cmake --preset windows-v143-sdk-tests
cmake --build --preset windows-v143-sdk-tests-release
ctest --preset windows-v143-sdk-tests-release
cmake --build --preset windows-v143-sdk-tests-debug
ctest --preset windows-v143-sdk-tests-debug
```

PowerShell 7.2+，仅在目标不存在且确认要导出时操作。准备阶段消费上面**已经构建好的** SDK；源代码或构建选项有变化时须先重建相应目标。运行名必须是一个没有使用过的名称。默认 VS Code 任务使用同一个默认运行名。

```powershell
pwsh -NoProfile -File ./scripts/export_candidate.ps1 -Prepare -RunName sdk-my-run
# 先确认两套独立消费、公开头边界与示例结果，核对 build/sdk-my-run/package/manifest.json。
pwsh -NoProfile -File ./scripts/export_candidate.ps1 -Publish -RunName sdk-my-run
```

脚本先在 build 下分别安装，单独配置、构建和运行包内工作台。第二步只在记录的源码摘要、清单及每个文件一致且目标不存在时，将同一目录搬至 `sdk/candidate`。它不决定是否通过人工验收，不覆盖已存在的候选，不管理旧包或 current。

## 读一条数据，分清三类失败

1. [配置入口](../../src/config_frontend_yaml/protocol_loader.cpp) 区分读取、YAML 转换与严格 JSON 编译。先看阶段和错误码，再看编译器指针、YAML 位置和是否为近似位置。语法失败不自动换解析器。
2. [按名称绑定](../../include/pae/binding.h) 只在准备时查找 Pipeline、Message、Field、Enum。每个句柄属于原冻结实例。配置重排后重新按 ID 绑定；即使下标相同也不能跨实例使用。绑定失败看 `BindingStatus`，底层失败另看原执行回执。
3. [通道回执](../../include/pae/host_endpoint.h) 区分切出的候选、已消费前缀、成功解析次数、业务回调返回及是否需要复位。某批中间一帧失败时，最后一帧可以成功；请同时读 `status`、`codec_status`、`last_codec_failure`。用 [DescribeFailure](../../include/pae/diagnostic.h) 辅助解释，未知位置留空。有消息下标或字段平铺下标时，用产生该回执的同一计划的 Message / Field 查询 ID。
4. 字段视图由执行对象和调用期输入支撑。回调内即时消费或显式复制选定字段；不能在输入被覆盖或执行对象销毁后再对旧视图做有效性探测。Snapshot 需要拷贝和分配；不保存借用句柄用于跨线程读取。

## 本机软件证据（P1～P3 功能基线，非整理后复跑）

v142 历史行为基线 Debug、Release 各 39/39；v143 离线测试各 43/43，Release 另有 3 项绑定及头文件定向补验。两套正式 DLL 各由独立消费者构建并运行过工作台；纯 JSON 静态 Release 正常消费且按预期拒绝要求 YAML 的工程。旧 Lab 路线仅验证配置和非 Qt Host 目标，未重建或运行完整 Lab。

本机复核包：`deliverables/evidence/pae_p123_20261231/phase_summary.md`，含原始失败记录索引。仍有 MSVC C4251 提示，要求编译器及 CRT 同配，不承诺跨工具链的二进制兼容性。没有使用私有协议、真实设备或 Linux 运行环境。
