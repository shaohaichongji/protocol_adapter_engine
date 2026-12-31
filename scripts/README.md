# 工程脚本

| 入口 | 用途 |
| --- | --- |
| [export_candidate.ps1](export_candidate.ps1) | 0.2.0 Windows x64 候选。先按[工程说明](../docs/engineering/pae-p123.md)准备并验证，再由维护者决定是否发布到空的 `sdk/candidate/`。不会晋升 current。 |
| [check-portable-paths.ps1](check-portable-paths.ps1) | 提交前检查文档与工作区入口中的机器路径。 |
| [legacy-v142/](legacy-v142/) | 旧 SDK、Qt Lab 体验包和教学补丁的配套脚本。不是新 SDK 导出入口。 |

旧包的 `package_sdk_stage3.ps1` 使用 0.1.0/C++17 时代的目录和工具链；复现历史交付时须使用对应历史源码、依赖与清单。其余打包脚本依赖同目录的 `verify_yaml_sdk_package.ps1` 或旧版文档投影。历史报告中的 `scripts/package_*.ps1` 等路径记录当时位置，不表示能在新树上直接重跑。

两份 2026-09 的一次性清理脚本原本已永久停用，现已移除。构建保留和精确清理规则见[这里](../docs/engineering/build-artifact-retention.md)。
