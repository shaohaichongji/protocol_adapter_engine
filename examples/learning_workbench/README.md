# PAE 学习工作台

从 [main.cpp](main.cpp) 的 main 开始。一次运行按顺序加载两份公开合成配置，检查完整帧、文本模板和连续字节流。全程使用内存样本，无需设备。二进制取材于公开 YAML SDK 三字节示例，改用定长切帧。文本取材于公开 ASCII 流式示例，只保留 greeting 并改为完整记录输入。

## 独立运行

在本目录打开 PowerShell，使用支持下述生成器的 CMake、MSVC v143 和包含 yaml_frontend 的同批 PAE 0.2 安装包。下面以 `sdk/candidate/Release/examples/learning_workbench/` 为例；构建目录应在 SDK 之外。

```powershell
$pkg = (Resolve-Path '../..').Path
$out = Join-Path $env:TEMP 'pae-learning-release'
cmake -S . -B $out -G "Visual Studio 18 2026" -A x64 -T "v143,version=14.44.35207" "-DPAE_DIR=$pkg/lib/cmake/PAE" "-DCMAKE_CONFIGURATION_TYPES=Release"
cmake --build $out --config Release --target pae_learning_workbench --parallel 2 -- /nr:false
& "$out/Release/pae_learning_workbench.exe"
```

独立构建会把 assets 复制到程序旁，Windows 动态版还会在链接后复制 PAE DLL。移动时一起带走。Windows 通过宽字符模块路径定位配置，Linux 请用相对或绝对路径调用程序。

## 从源码树运行

在仓库根目录执行。下面使用 VS 多配置默认布局和根工程的 bin 输出目录。

```powershell
cmake --preset windows-v143-examples
cmake --build --preset windows-v143-examples-release --target pae_learning_workbench
& ./build/windows-v143-examples/bin/Release/pae_learning_workbench.exe
```

## 预期输出

```text
PAE SDK 0.2.0
Loaded YAML + JSON
Binary AA 12 34 -> 4660; 258 -> AA 01 02
ASCII name=A rx_code=OK snapshot=A TX A!Z\r\n
Rejected decode/UNKNOWN_MESSAGE; delivered=0
Stream buffered=2 then 0; values=7,9
Reset buffered=0; resumed=258
PAE_LEARNING_WORKBENCH_PASS
```

退出码 0 表示全部对照通过。失败时查看标准错误里的步骤及诊断，退出码为 1。修改示例目录内的资产后重新构建目标以刷新运行副本。

- [阅读路线](docs/阅读路线.md)
- [配置字段说明](docs/配置字段说明.md)
- [能力覆盖表](docs/能力覆盖表.md)
