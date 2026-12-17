# Cubase MCP · Windows 公开试测

[中文试测指南](docs/TESTING.md) · [English quick start](docs/QUICKSTART.en.md) · [反馈一次实际操作 / Report a test](https://github.com/weixuyang0719-source/cubase-mcp/issues/new?template=field-test.md) · [使用说明与第三方材料](NOTICE.md)

用自然语言让助手在 Cubase 里编辑 MIDI、调整自动化、改音色或导出分轨。你可以先在临时工程试一件小事，比如把一小节钢琴复制到下一段，看看延音踏板有没有一起过去。

**先看版本**　宿主内原生桥只针对 Windows x64 的 Cubase Pro 15.0.30.287。它通过逆向分析得到的非公开接口与 Cubase 互操作，可能引起宿主异常或工程更改。请先备份，用可丢弃的空工程试测。其他版本可以先跑[离线示例](#第一步-离线试跑)。这是独立社区项目，与 Steinberg、Yamaha 无隶属关系，未获其背书。

**想帮忙试试？** 选一件平时会做的事，先照自己的习惯做一次。告诉我们哪一步让你接手了鼠标、哪条提示不好懂，或者哪项在你的机器上一次就成功。中英文都欢迎。Issues 公开可见，发帖前请移除个人信息和未授权内容。

**试测请使用 `main`**。历史标签 `v1.3.0` 和 `v1.3.1` 保留了当时的私人试测说明。主分支在 1.3.1 后加入[无轨道 Init](docs/SYNTH.md)，需要本机已安装的插件和配套的离线宿主，无需为此更新 Cubase 原生桥。

本仓库包含 Python stdio 服务、Cubase 进程内的 C++ 桥和可选的音频监听扩展。监听默认关闭。

本次新增用法见 [精简 MIDI 回执、FX 轨道颜色与倍率](docs/STDIO-CLIENT.md) 和 [按面板单位设置包络](docs/SYNTH.md)。FX 轨道颜色需要同步构建本版的原生桥。

| 想做什么 | 从哪里开始 |
| --- | --- |
| 先看实现思路和工具覆盖 | [架构与取舍](docs/ARCHITECTURE.md) · [工具清单](docs/TOOLS.md) · [接口 JSON](docs/tools.full.json) |
| 没安装 Cubase，先跑离线用例 | [第一步](#第一步-离线试跑) |
| 有相同版本，想验证实机 | [第二步](#第二步-核对宿主与构建) · [试测步骤和反馈模板](docs/TESTING.md) |
| 研究实时音频回听 | [可选监听扩展](extensions/codex-listen/README.md) |

## 1.3.1 从哪里开始

1. **想试试印象里最难改的音色**，可以先运行下方 `scripts/synth_roundtrip.py`。它会生成一个临时 Vital 文件，通过 `synth_patch` 把 Release 调到 85 ms，另存并读回。然后按[音色编辑示例](docs/SYNTH.md)换成自己的预设。需要用真实插件离线试听时，再构建[可选合成器宿主](extensions/synth-host/README.md)。
2. **想测 Kontakt 8**，在测试工程中选择机架，用 `kontakt_rack` 读取槽位、控制来源，再试分层加载或路由。[1.3.1 试测清单](docs/UPGRADE-1.3.md)列出了调用和环境要求。
3. **想测大工程协作**，按[大工程对照指南](docs/PAGING.md)读取音频事件，在两次读取之间改一次静音或换一次乐器。请分开记录等待回执的时间、拖动时最长的停顿和播放有没有断音。

从旧版升级请先看[更新和回退](docs/UPGRADE-1.3.md)。普通入口继续默认关闭监听。仅查看代码、枚举工具或跑离线用例时，原有 Cubase 和桥可以保持原样。

## 支持范围

目标是 **Windows x64、Cubase Pro 15.0.30，Cubase15.exe 文件版本 15.0.30.287**。本桥依赖这一构建的内部对象布局与宿主行为。即使市场版本相同，文件指纹也可能不同。其他构建及 Cubase 16 可以先参考工具契约和离线测试，不能据此推定原生兼容。请使用自己的合法安装。

原生桥构建标识为 `580fc50bdfcf5aca`。通信邮箱、空白模板、素材库和辅助程序使用试测者本机的配置。详见[验收范围](docs/VALIDATION.md)。

## 第一步 离线试跑

在仓库根目录打开 PowerShell。下例使用 64 位 Python 3.14，固定了参考环境的直接依赖版本。普通使用也可以按 `pyproject.toml` 声明的范围安装。

```powershell
py -3.14 -m venv .venv
$python = ".\.venv\Scripts\python.exe"
& $python -m pip install -c constraints-tested.txt .
& $python -B -m unittest discover -s tests -v
& $python scripts/catalog.py --profile full
& $python scripts/catalog.py --tool part_duplicate
& $python scripts/synth_roundtrip.py
& $python scripts/midi_roundtrip.py
```

最后一条会生成一个带变速、两条乐器轨和延音踏板的临时 MIDI 文件，让 MCP 依次检查、拆分、合并，再独立核对事件。看到 `PASS` 就完成了第一轮功能测试，材料会随临时目录一起清理。

工具枚举在临时目录启动真正的 stdio 服务，只做初始化和 `tools/list`。三个配置依次为 `core` 49 项、`full` 81 项、`maintenance` 84 项。建议首轮使用 full。要导出接口供另一套程序对接，可以运行以下命令，新文件会落在本地。

```powershell
& $python scripts/catalog.py --profile full --json tools.local.json
```

## 第二步 核对宿主与构建

```powershell
& $python scripts/check_host.py
```

使用非默认程序目录时通过 `--exe` 指向本机 Cubase15.exe。该脚本仅计算文件指纹。若不匹配，请保留结果并停止原生安装。**不要改掉版本判断再加载。**

确认匹配后，阅读 [原生桥构建、安装与回退](native/README.md)。请使用本机编译的桥，并保留本次构建的清单。先完成离线构建和检查，安装或卸载前正常退出 Cubase。此仓库没有附带预编译 DLL、Cubase 程序、厂商 SDK、用户工程、音色、采样或媒体索引。

## 第三步 接入客户端

在测试者自己的虚拟环境中生成配置。命令只打印到控制台，不会写入用户配置。复制所需的一种格式即可。若已有同名服务，避免同时运行两套控制同一宿主。

```powershell
& $python scripts/config.py
& $python scripts/config.py --format json
```

- 默认通信目录是 `%LOCALAPPDATA%\Cubase MCP\cubase-internals`。桥与客户端要使用同一个 Windows 账户、同一个目录。不要把通信目录放入同步盘或共享盘。
- 只有需要搜索个人素材时才为生成器加 `--media-root` 或 `--sound-root`。可以重复指定。生成的配置含本机路径，请留在本地。
- 安装后启动 Cubase，停留在空 Hub，任选一种方式做首次检查。可在 MCP 客户端调用 `cubase_status`，或运行下方命令。它只向已安装的桥请求一次状态，输出中不列工程名和路径。

```powershell
& $python scripts/connection.py --host
```

先检查 `connected`、构建 ID 和挂起回执。按 [试测指南](docs/TESTING.md) 在空 Hub 试用 `project_create(name="FirstStudy", bpm=90)`。有空白模板时优先走本地副本。首次使用没有模板时，客户端会尝试从空闲 Hub 的工程页创建空白工程。该路径需要可见的窗口、UI 桥以及中文或英文 Windows OCR，后台专用模式下停用。如果 Cubase 使用默认媒体目录，回执会注明另存 CPR 后媒体目录仍由宿主决定。

也可用 Cubase 将空工程普通另存为 `%LOCALAPPDATA%\Cubase MCP\templates\empty.cpr`，或设置 `CUBASE_MCP_EMPTY_TEMPLATE`，或显式传 `template_path`。不会自动选择其他工程代替空白模板。独立脚本可使用[连续调用示例](docs/STDIO-CLIENT.md)，一次握手连续处理建轨、MIDI、发送及保存。

## 使用约定

- MCP 服务拥有实际的工程编辑、插件控制和文件导出能力。只连接可信的本地客户端。浏览接口时不必启动宿主或启用监听。
- 先从 `project_overview` 取得当前 ID，再进行编辑。用户切换工程后重新读取。调用超时或结果未知时，先查状态和实际对象，避免重复创建或重复加载。
- 素材、工程和音频默认留在测试者电脑。连接模型或启用音频、截图工具后，内容可能随工具回执发送给所用客户端和模型服务。只在有权使用的测试材料上操作。
- 请用[试测反馈模板](https://github.com/weixuyang0719-source/cubase-mcp/issues/new?template=field-test.md)记录最少步骤和脱敏结果。请勿公开配置、绝对路径、完整日志、工程、商业预设或音频。
