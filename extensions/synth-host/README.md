# 可选扩展 · 合成器离线宿主

`synth_patch` 的文件解析和纯文件编辑可单独使用。需要让已安装的 VST3 重新打开预设、渲染试听或打开独立编辑器时，再构建本扩展。各程序由 MCP 按需启动，使用独立工作目录，均不需要启动 Cubase。

| 程序 | 负责的工作 | 使用边界 |
| --- | --- | --- |
| `PatchDesk.exe` | 读取初始状态、查询和修改公开参数、重载检查、音符试听、独立编辑器 | `editor` 会打开可见的插件窗口。此版试听接收音符、速度和时长，不回放 Cubase 插入链、轨道自动化或完整 MIDI 控制器数据。 |
| `Wire.exe` | 分别运行 NEXUS 与 Snap Heap，供 `wire` 处理路由、参数变化和试听 | 需要任务涉及的插件。外部 Snap Heap 链和 NEXUS 内部效果分开处理。 |
| `NexusGraph.exe` | 通过独立桌面上的 NEXUS 原生编辑器访问路由、效果和宏 | 依赖本机 NEXUS 界面和 Windows UI Automation。版本或界面行为变化时可能无法获取控件。 |

客户端仅识别支持列表中的本地插件。请自行安装并授权需要的插件及其音色库。插件使用当前用户权限运行，可能自行读取资源、联网或弹出对话框。独立进程可以隔离宿主状态，不能隔离不可信插件的文件和系统访问。

## 构建并检查

在 Windows x64 上准备 Visual Studio 的 C++ 桌面工具链、Windows SDK、CMake 和自备的 VST3 SDK 源码。SDK 需包含 `base`、`cmake`、`pluginterfaces`、`public.sdk` 子模块和 `LICENSE.txt`。仓库仅提供本项目的源码和构建逻辑，构建过程直接使用本地 SDK，生成目录附带其许可文本。

以下命令在本目录的开发者 PowerShell 中运行。先将 `VST3_SDK` 设为本地 SDK 根目录，使用新的、仅自己可写的构建目录。实测组合为 Visual Studio 18 2026、MSVC 19.51、CMake 4.3.1 和 VST3 SDK 3.8.1。其他 Visual Studio 版本需选择本机 CMake 支持的生成器。

```powershell
cmake -S . -B build -G "Visual Studio 18 2026" -A x64 "-DSDK=$env:VST3_SDK"
cmake --build build --config Release --target SynthHost
ctest --test-dir build -C Release --output-on-failure
```

`build\host\Release` 下应有三个 EXE、`host.json` 和 `VST3-SDK-LICENSE.txt`。三个启动测试会比对清单中的 SHA-256 并验证程序能拒绝缺少参数的请求。它们不加载插件，也不验证授权、界面操作、预设重载结果或声音。更换 SDK 或工具链时请重新构建并运行测试。

## 在 MCP 服务端启用

让**启动 MCP 的进程**读取本机构建清单。若从同一 PowerShell 启动服务，先运行下面的命令。

```powershell
$env:CUBASE_MCP_SYNTH_HOST = (Resolve-Path -LiteralPath .\build\host\Release\host.json).Path
```

若客户端管理 stdio 服务，请把上面得到的绝对路径填到该服务的 `env` 下的 `CUBASE_MCP_SYNTH_HOST`，再新建连接。无需把辅助程序放到 VST3 扫描目录，也无需修改 Cubase。清单和程序应在同一个受信任的本地目录中，避免使用共享盘、目录联接或符号链接。勿将路径作为 `jobs` 参数传入。

清单协议为 `schema=1`，`sha256` 按固定 EXE 名称记录小写摘要。清单可检测文件变化，无法证明来源可信。请只使用自己从可信源码构建的整套文件。若清单、程序或摘要不匹配，客户端会拒绝相应操作。请重新构建，避免手填摘要。撤销配置时移除该服务的环境变量并重开连接。原有固定摘要的本地安装仍可按原方式使用。

首次试听建议使用自己生成的预设文件，保留原件并检查输出电平。Phase Plant 试听会给异步波表资源留出预载时间，仍需单独试听关键层。文件重载、离线试听和轨上实听分别验证不同结果。具体调用见 [合成器工作流](../../docs/SYNTH.md)。
