# ProtocolAdapterEngine

ProtocolAdapterEngine（PAE）是面向工业私有协议的配置驱动 C++ 协议能力库。它负责严格配置编译、冻结 Plan、完整记录 Decode/Encode、有限协议范围内的 Framing、Integrity 和 Host 接入；不拥有 Socket、串口、设备线程、重试、业务路由、设备生命周期或 UI。

Qt Lab 是 PAE 的独立离线观察与交互工具，不进入 PAE Core 依赖链，也不替代真实宿主、硬件或现场验收。

## 从这里开始

新开发建议先走 [工作台调用链](docs/architecture/README.md)，再按需查 [接口与使用边界](docs/contracts/README.md)。[当前阶段](docs/engineering/post-dec040-roadmap.md)与[整理验证](docs/engineering/pae-repository-cleanup-20261231.md)单列；历史日期或成品名不是当前源码版本。

| 目标 | 入口 |
| --- | --- |
| 了解能力和边界 | [01 项目定位与能力边界](docs/guides/01-项目定位与能力边界.md) |
| 启动本机 Lab | [02 首次运行与 Lab 体验](docs/guides/02-首次运行与Lab体验.md) |
| 在 Windows C++ 工程中接入 | [03 Windows SDK 集成](docs/guides/03-Windows-SDK集成.md) |
| 编写第一份配置 | [04 协议配置入门](docs/guides/04-协议配置入门.md) 与 [Schema 索引](schema/README.md) |
| 阅读源码或参与维护 | [05 架构与代码阅读](docs/guides/05-架构与代码阅读.md) |
| 构建、测试和排错 | [06 构建测试与问题定位](docs/guides/06-构建测试与问题定位.md) |
| 查契约和验证记录 | [文档入口](docs/README.md) |

## 首次使用：C++20，无需 Qt

在 Windows x64 上使用 MSVC v143（14.44.35207）。如已有打包好的候选，直接从仓库根执行：

```powershell
& ./sdk/candidate/Release/bin/pae_learning_workbench.exe
```

若只有源码，打开 [PAE.code-workspace](PAE.code-workspace)，或用支持 VS 18 2026 的 CMake：

```powershell
cmake --preset windows-v143-examples
cmake --build --preset windows-v143-examples-release --target pae_learning_workbench
& ./build/windows-v143-examples/bin/Release/pae_learning_workbench.exe
```

看到 `PAE_LEARNING_WORKBENCH_PASS` 且退出码为 0 后，从 [工作台阅读路线](examples/learning_workbench/docs/阅读路线.md) 追到 [main.cpp](examples/learning_workbench/main.cpp)。接自己的项目看 [SDK 接入](docs/sdk/README.md)；维护者看 [P1～P3 分层、构建与验证](docs/engineering/pae-p123.md)。

## 本机交付身份

- 新工程使用 0.2.0 的 `sdk/candidate/{Release,Debug}` 验收。默认 DLL，YAML 为可选静态附加库；不随 Git 分发。未晋升 `current`。该候选先于本轮仓库整理生成，原始清单保留，不代表整理后源码重新出包。
- 旧 Qt 5.13 Lab 体验继续使用 [adeae30 原包](deliverables/README.md)。`b12ad80`、`7b4205e` 与 `fe1683c` 是历史对照；旧 DLL、旧头和新库不能混用。
- 只验证本机匿名合成数据及接口行为；不承诺稳定 ABI、Linux、生产可用性或现场设备验收。

## 工程边界

- 权威 Schema 当前枚举 0.1～0.11，但版本号不表示所有工具都支持同一能力组合。
- 真实协议资料、客户/线路信息、生产代码和现场报文默认不进入本仓库 Git 历史。
- 仓库尚未授予项目级开源或商业分发许可；第三方许可证不替代 PAE 自身授权。
- 历史根 README 正文完整保存在[归档快照](docs/archive/root-readme-history-20260921.md)。
