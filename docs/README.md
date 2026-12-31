# 文档入口

这里保存 PAE / Lab 的通用文档，不包含真实协议资料或外部生产项目内容。新用户先走顺序指南；维护者需要精确事实时再进入工程依据，不要从历史阶段报告倒推当前行为。

开发入口：先跑 [C++20 综合案例](../examples/learning_workbench/README.md)，再读 [SDK 使用说明](sdk/README.md) 和 [P1～P3 构建及验证边界](engineering/pae-p123.md)。

## 面向使用者

| 目的 | 入口 |
| --- | --- |
| 从零理解项目 | [01 项目定位与能力边界](guides/01-项目定位与能力边界.md) |
| 直接启动本机 Lab | [02 首次运行与 Lab 体验](guides/02-首次运行与Lab体验.md) |
| 接入 Windows x64 SDK | [03 Windows SDK 集成](guides/03-Windows-SDK集成.md) |
| 编写 `*.pae.json` | [04 协议配置入门](guides/04-协议配置入门.md)、[Schema 索引](../schema/README.md) |

## 面向维护者

| 目的 | 入口 |
| --- | --- |
| 阅读架构和源码 | [工作台调用链](architecture/README.md)、[05 架构与代码阅读](guides/05-架构与代码阅读.md) |
| 构建、测试和排错 | [06 构建测试与问题定位](guides/06-构建测试与问题定位.md) |
| 归档版 installed SDK 构建 Qt Lab | [standalone README](../tools/protocol_lab_ui/standalone/README.md) |
| 查契约、设计和验证记录 | [公开合同](contracts/README.md)、[工程依据索引](engineering/README.md) |
| 查已替代资料 | [历史归档](archive/README.md) |
| 管理中间构建与清理 | [保留规则](engineering/build-artifact-retention.md)、[本轮清理记录](engineering/pae-repository-cleanup-20261231.md) |

## 如何区分源码、候选和旧包

- 现行源码从 [P1～P3](engineering/pae-p123.md) 和 [工程脚本](../scripts/README.md)开始。`sdk/candidate/` 是本机验收对象，不随 Git 分发，也不是每次改动后自动更新的产物。
- 本机仍有 `adeae30` 版旧 Lab。远端历史记录中的 `9680cf9` 是另一批交付；两者的区别见[本地交付说明](../deliverables/README.md)。旧 [中文协议教程](experience/tutorials/README.md)可用于学习配置，不是 0.2.0 的构建手册。
- [旧工程索引](engineering/history-index-20260927.md)和[归档](archive/README.md)保存历史依据。所有“通过”只对各自记录的样例、平台及构建身份有效。
