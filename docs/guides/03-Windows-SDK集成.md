# 03 Windows SDK 集成

## 0.2.0：使用成品库

先运行 `sdk/candidate/Release/bin/pae_learning_workbench.exe`，然后参照 [包内说明](../sdk/README.md) 编译自己的程序。选择 `sdk/candidate/Release/` 或 `Debug/` 单个前缀，C++20、MSVC v143、x64 与 CRT 成对使用。

新工程直接链接 `PAE::pae`。若还需要 `LoadProtocolFile` 或 YAML，再请求 `yaml_frontend` 并链接 `PAE::yaml_frontend`。优先用 [工作台](../../examples/learning_workbench/README.md) 中的名称绑定方式，勿记录跨版本下标。仅源码工作区可用 [新版构建流程](../engineering/pae-p123.md) 准备候选。


## 先判断你使用的是哪一种入口

| 情况 | 应使用什么 | 不要混用 |
| --- | --- | --- |
| 只有仓库源码 | [学习工作台](../../examples/learning_workbench/README.md) 或 [源码消费示例](../../examples/public_api_compile/CMakeLists.txt) | 不依赖忽略入库的候选目录 |
| 已有成品 | 选同一个前缀的头、CMake 包、导入库、DLL；先用包内工作台验证 | 不从本地构建树补 DLL，不拼接 Debug/Release |
| 旧 Lab／七包复核 | [v142 历史说明](旧版-v142-SDK集成.md) 和 [成品入口](../../deliverables/README.md) | 历史使用记录不代表新 SDK 已被 Lab 接入 |

源码接入和安装包接入选其一。头文件只用公开路径 `pae/...`，不引用 `src/`。状态、绑定、视图的使用期限见[调用合同](../contracts/README.md)。
