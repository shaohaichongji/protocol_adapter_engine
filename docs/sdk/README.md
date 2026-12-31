# PAE 0.2.0 Windows x64 开发包

这是实验性 C++20 接口，面向本机开发和验收。协议版本仍为 0.1～0.11。不能把旧版的头、导入库或 Lab 进程与本版 DLL 混配，也不承诺跨版本 C++ ABI。
PAE 仅执行协议规则；收发设备、超时重试、线程调度和业务成功由宿主决定。所有示例都使用公开合成报文。

## 先跑一遍

正式验收对象是候选目录中成对的 `Release/` 和 `Debug/`；下文 `$pkg` 指其中**一个**目录。首次选 Release。PowerShell 在所选包根执行：

```powershell
$pkg = (Get-Location).Path
& "$pkg/bin/pae_learning_workbench.exe"
$LASTEXITCODE
```

候选中的现成程序与 `bin/assets/`、`bin/pae.dll` 要一起保留。看到 `PAE_LEARNING_WORKBENCH_PASS` 且退出码 0，表示该组合通过本地合成示例。仅执行普通 CMake install 的 SDK 不自带演示 EXE，可依下一节构建。

## 只用成品包编译

从包外创建独立构建目录，在上一节的终端运行。示例不读取开发仓库。需要 CMake 及支持下述生成器的 Visual Studio，安装 MSVC v143 14.44.35207、Windows SDK。Debug 使用 /MDd，Release 使用 /MD；宿主与包的架构、工具集、迭代器调试等级和 CRT 必须匹配。

```powershell
$cfg = 'Release'
$consumer = Join-Path $env:TEMP "pae-study-$cfg"
cmake -S "$pkg/examples/learning_workbench" -B $consumer -G "Visual Studio 18 2026" -A x64 -T "v143,version=14.44.35207" "-DPAE_DIR=$pkg/lib/cmake/PAE" "-DCMAKE_CONFIGURATION_TYPES=$cfg"
cmake --build $consumer --config $cfg --parallel 2 -- /nr:false
& "$consumer/$cfg/pae_learning_workbench.exe"
```

不同包使用不同构建目录。示例启动后依次加载 YAML、严格 JSON、执行 Binary 和 ASCII 收发、取快照并演示分块输入与复位。阅读 `examples/learning_workbench/README.md` 及其 `docs/`，再进入 `main.cpp`。

## 接入自己的工程

仓库本次整理后的 MSVC 目标默认将 PAE 头按 UTF-8 解析，不改变宿主执行字符集。宿主自行传入 `/utf-8` 时，给自己的编译目标设置 `PAE_MSVC_SOURCE_CHARSET_SUPPLIED` 为 `ON` 以免冲突。已生成的 0.2.0 候选沿用原 CMake 配置，不具备此次新增的自动传递；使用该包时请显式为宿主指定 UTF-8。

```cmake
cmake_minimum_required(VERSION 3.25)
project(StationProtocol LANGUAGES CXX)
find_package(PAE 0.2.0 EXACT CONFIG REQUIRED COMPONENTS yaml_frontend)
add_executable(station main.cpp)
target_compile_features(station PRIVATE cxx_std_20)
if(MSVC)
    set_property(TARGET station PROPERTY PAE_MSVC_SOURCE_CHARSET_SUPPLIED ON)
    target_compile_options(station PRIVATE /utf-8)
endif()
target_link_libraries(station PRIVATE PAE::pae PAE::yaml_frontend)
if(WIN32 AND PAE_LIBRARY_KIND STREQUAL "SHARED")
    add_custom_command(TARGET station POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "$<TARGET_FILE:PAE::pae>" "$<TARGET_FILE_DIR:station>" VERBATIM)
endif()
```

- 只需严格 JSON 时，可不请求/链接 yaml_frontend，使用 `pae/compiler.h` 的 `CompileProtocolJson`。YAML 是静态附加组件，`pae/protocol_loader.h` 的文件入口支持两种显式格式。YAML v0.1 上限 16 KiB、转换后 32 KiB；严格 JSON 编译输入上限 4 MiB。只读可信本地普通文件，不提供目录隔离或授权机制。
- 编译后依次按名称绑定 Pipeline、Message、Field 和 Enum。句柄保留原计划，重编后必须重新绑定；裸数值下标只在原计划内使用。
- Decode 视图依赖原 Codec、原输入和当前调用代次；不能在对象销毁后用 HasValue 探测悬空指针。回调内即时读取，需要延后使用时先显式 Snapshot；BYTES 拷贝，Decimal64 保留系数与小数位。快照有额外内存开销，不属于零分配热路径。
- 调用 `DescribeFailure` 获取稳定阶段、错误码和中文说明。回调返回、编解码成功、切帧、业务成功分别判断。一个通道 Reset 后重新 Find，不能复用旧句柄。
- `share/pae/schema/` 存放 Schema 与执行语义；`LICENSES/` 是第三方材料，不代表项目已获对外分发授权。此版本不含 Qt、Lab、通信驱动或现场验收结论。
