# Cubase MCP

<p align="center">
  <strong>面向 Windows 平台 Steinberg Cubase Pro 15 的 Model Context Protocol (MCP) 服务端</strong>
</p>

<p align="center">
  <a href="https://modelcontextprotocol.io"><img src="https://img.shields.io/badge/MCP-stdio-2563eb.svg" alt="Model Context Protocol"></a>
  <img src="https://img.shields.io/badge/Platform-Windows%20x64-0078d4.svg" alt="Platform: Windows x64">
  <img src="https://img.shields.io/badge/Cubase-Pro%2015.0.30.287-e11d48.svg" alt="Cubase Pro 15.0.30.287">
  <img src="https://img.shields.io/badge/Python-3.12%2B-3776ab.svg" alt="Python 3.12+">
  <img src="https://img.shields.io/badge/Tools-81%20MCP%20Tools-16a34a.svg" alt="81 MCP Tools">
  <a href="NOTICE.md"><img src="https://img.shields.io/badge/License-Source--Available%20(NOTICE.md)-475569.svg" alt="Source-Available"></a>
</p>

<p align="center">
  <a href="README.md">English</a> · <strong>简体中文</strong> · <a href="docs/TOOLS.md">工具索引</a> · <a href="docs/ARCHITECTURE.md">架构设计</a> · <a href="NOTICE.md">法律声明</a>
</p>

---

**Cubase MCP** 让支持 Model Context Protocol (MCP) 的 AI 客户端——包括 **Claude Desktop**、**Cursor**、**OpenAI Codex**、**Claude Code**、**Windsurf** 及自定义 stdio Agent——直接、闭环地控制 Windows 上的 **Steinberg Cubase Pro 15**。

不同于脆弱的虚拟 MIDI 转发或盲点界面脚本，Cubase MCP 由强类型的 Python MCP stdio 服务端与运行于宿主进程内的 C++ 原生桥（`CodexMultiBridge.dll`）协同构成，完整暴露 **81 个结构化工具（Tools）**、**8 个实时资源（Resources）** 和 **6 个工作流提示词（Prompts）**，覆盖 MIDI 编曲、编排、混音路由、自动化、VST/合成器音色编辑、Kontakt 8 机架控制以及经校验的多通道音频导出。

> [!IMPORTANT]
> **版本兼容性与安全提示**
> - 进程内原生桥严格面向 **Windows x64 · Steinberg Cubase Pro 15.0.30（`Cubase15.exe` 文件版本 `15.0.30.287`）**，安装前必须通过 `scripts/check_host.py` 校验精确 SHA-256 指纹。
> - 原生桥通过逆向分析得到的非公开接口与宿主互操作，存在引起宿主异常或修改工程数据的风险。操作前请先备份，并优先在可丢弃的测试工程中验证。
> - **无 Cubase 也可离线体验**：MCP Schema 枚举、标准 MIDI 文件（SMF）拆分合并、结构化合成器预设编辑及全部 Python 单元测试均可在离线环境运行。
> - 本项目为独立社区项目，与 Steinberg Media Technologies GmbH 及 Yamaha Corporation 无隶属关系，未获其背书。源码公开但未授予通用开源许可，详见 [NOTICE.md](NOTICE.md)。

---

## 核心特性

- **完整支持 MCP 三大原语**：提供分档暴露的 **81 个工具**（`core` 49 / `full` 81 / `maintenance` 84）、**8 个 `cubase://` 资源**与 **6 个内置工作流 Prompts**，并标注标准 MCP `ToolAnnotations`（`readOnlyHint`、`destructiveHint`、`idempotentHint`）。
- **高精度 MIDI 与编排控制**：支持音符、CC、弯音、触后、单音表情（Note Expression）、Expression Map、速度/拍号与标记的读写、变换与亚 tick 精度复制；原生支持音乐坐标（如 `2:1`、`1/8T`、`sci:D4` 与 Cubase `C3=60` 音名）。
- **混音、路由与自动化**：读写推子、声像、静音、独奏、Channel Strip 通道条、音频/MIDI 路由、FX 发送（`1–8`）、侧链、实时电平/LUFS 响度监测，以及逐点或批量自动化曲线编辑。
- **插件、合成器音色与 Kontakt 8**：搜索、加载、排序并读写 VST 插件参数；通过 `synth_patch` 对 **Serum 2**、**Vital**、**Phase Plant**、**Spire** 和 **NEXUS** 进行结构化预设检查、对比、局部编辑与无轨道 `init` 建音色；通过 `kontakt_rack` 管理 **Kontakt 8** 多槽位、快照与内部 MIDI 路由。
- **无窗口分轨导出与写入安全**：支持多通道批量混缩与就地渲染，配合 WAV 完整性核验；内置工程身份锁、目标插件身份核验、SQLite 持久写入恢复日志及精简批处理回执（`receipt="ids"` / `"summary"`）。
- **可选扩展（默认关闭）**：
  - **离线 VST3 合成器宿主**（`extensions/synth-host`）：无需启动 Cubase，即可隔离验证插件重载、生成 Init 初态预设并渲染等响 A/B 试听音频。
  - **实时音频回听**（`extensions/codex-listen`）：按需启用的 VST3 监听插件与独立入口，支持按乐句抓取总线音频及等响 A/B 对照。

---

## 系统架构

```text
┌─────────────────────────────────────────────────────────────┐
│  MCP 客户端 (Claude Desktop / Cursor / Codex / Claude Code)  │
└──────────────────────────────┬──────────────────────────────┘
                               │ MCP over stdio (JSON-RPC)
┌──────────────────────────────▼──────────────────────────────┐
│  cubase-mcp (Python MCP 服务端)                              │
│  • 81 Tools (core / full / maintenance) · 8 Resources · 6 Prompts
│  • 门面层、音乐时间规划、对象身份与写入安全守卫                 │
│  • 离线 MIDI / SMF 与合成器预设引擎                           │
└───────────┬──────────────────────────────────┬──────────────┘
            │ 本地单用户通信邮箱                 │ 可选扩展（默认关闭）
            │ (%LOCALAPPDATA%\Cubase MCP\...)  │
┌───────────▼────────────────────────┐  ┌──────▼──────────────────────────┐
│  Cubase Pro 15.0.30.287 (Win x64)  │  │  • synth-host (PatchDesk/Wire)  │
│  • CodexMultiBridge.dll (C++)      │  │  • codex-listen (CubaseListen)  │
│  • 工程/混音/MIDI 作用域原生操作    │  └─────────────────────────────────┘
└────────────────────────────────────┘
```

完整请求生命周期、主线程让权策略与并发边界详见 [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)。

---

## 环境要求

### 离线功能与 MCP 服务端
- **操作系统**：Windows 10 / 11（64 位）
- **Python**：64 位 Python **3.12+**（参考依赖锁定文件已在 Python 3.14 上验证）

### 实机控制 Cubase（原生桥）
- **宿主软件**：正版 **Steinberg Cubase Pro 15.0.30**（`Cubase15.exe` 文件版本 `15.0.30.287`）
- **编译工具**：Visual Studio（含 **使用 C++ 的桌面开发** / MSVC x64）与 **Windows SDK**
- **仅提供源码**：本仓库不附带预编译 DLL、Cubase 程序、厂商 SDK、插件、商业预设或采样库，需在本地自行构建。

---

## 快速开始

### 1. 安装 MCP 服务端

克隆仓库并在独立虚拟环境中安装 `cubase-mcp`：

```powershell
git clone https://github.com/XDSK-Phase/cubase-mcp.git
cd cubase-mcp

py -3.14 -m venv .venv
$python = ".\.venv\Scripts\python.exe"
& $python -m pip install -c constraints-tested.txt .
```

> 如使用 Python 3.12 或 3.13，可直接运行 `& $python -m pip install .`，按 `pyproject.toml` 声明的版本范围安装依赖。

### 2. 离线验证（可选，无需安装 Cubase）

在触碰宿主前，可先在本地验证 MCP stdio 契约、单元测试以及 MIDI / 音色离线管线：

```powershell
& $python -B -m unittest discover -s tests -v
& $python scripts/catalog.py --profile full
& $python scripts/midi_roundtrip.py
& $python scripts/synth_roundtrip.py
```

- `catalog.py`：在临时目录启动真实 stdio 服务并执行 `initialize` 与 `tools/list`。
- `midi_roundtrip.py`：生成包含变速、多轨乐器与延音踏板的临时 MIDI 文件，经由 MCP 工具检查、拆分、合并并校验事件一致性。
- `synth_roundtrip.py`：生成临时 Vital 预设，调用 `synth_patch` 将 `env_1_release` 设为 `85ms` 另存并核对读回。

### 3. 核对 Cubase 版本并构建安装原生桥

先检查本机 `Cubase15.exe` 是否匹配已验证的构建指纹：

```powershell
& $python scripts/check_host.py
# 若安装于非默认目录，可显式指定路径：
# & $python scripts/check_host.py --exe "D:\Steinberg\Cubase 15\Cubase15.exe"
```

确认 SHA-256 匹配 `15.0.30.287` 后：
1. 在 **x64 Native Tools Command Prompt for Visual Studio** 中编译原生桥（详见 [native/README.md](native/README.md)）：
   ```bat
   python native\build.py
   ```
2. 将本地编译产物安装至 Steinberg Shared Components（预检与卸载回退步骤见 [native/INSTALL.md](native/INSTALL.md)）：
   ```powershell
   # 普通账户：创建通信邮箱并预检
   New-Item -ItemType Directory -Path "$env:LOCALAPPDATA\Cubase MCP\cubase-internals" -Force | Out-Null
   .\native\install.ps1 -Action Check

   # 退出 Cubase/Nuendo 后，在 64 位管理员 PowerShell 中安装：
   .\native\install.ps1 -Action Install
   ```
3. 启动 Cubase（停留在空 Hub 即可），运行连通性检查：
   ```powershell
   & $python scripts/connection.py --host
   ```
   确认返回 `connected: true`、`build_id` 与 `native/build/build.json` 一致（`v1.3.1` 为 `580fc50bdfcf5aca`），且 `pending_receipts` 为 `0`。

> [!WARNING]
> 如果 `check_host.py` 报告文件指纹不匹配，**切勿绕过版本校验强行加载原生桥**。请仅使用离线工具，并提交包含你本机 Cubase 构建版本号的 Issue。

---

## 接入 MCP 客户端

可使用内置脚本根据当前虚拟环境生成配置（仅输出到控制台，不会修改本机文件）：

```powershell
& $python scripts/config.py --format json   # 适用于 Claude Desktop / Cursor / Windsurf / VS Code
& $python scripts/config.py --format toml   # 适用于 OpenAI Codex
```

### Claude Desktop / Cursor / Windsurf / VS Code（`mcpServers` JSON）

将以下配置加入对应客户端的 MCP 配置文件（如 `%APPDATA%\Claude\claude_desktop_config.json`、`.cursor/mcp.json` 或 `.vscode/mcp.json`）：

```json
{
  "mcpServers": {
    "cubase": {
      "command": "C:\\path\\to\\cubase-mcp\\.venv\\Scripts\\python.exe",
      "args": [
        "-I",
        "-m",
        "cubase_mcp",
        "--profile",
        "full",
        "--mailbox",
        "C:\\Users\\<你的用户名>\\AppData\\Local\\Cubase MCP\\cubase-internals"
      ]
    }
  }
}
```

### OpenAI Codex（`~/.codex/config.toml`）

```toml
[mcp_servers.cubase]
command = "C:\\path\\to\\cubase-mcp\\.venv\\Scripts\\python.exe"
args = ["-I", "-m", "cubase_mcp", "--profile", "full", "--mailbox", "C:\\Users\\<你的用户名>\\AppData\\Local\\Cubase MCP\\cubase-internals"]
startup_timeout_sec = 60
tool_timeout_sec = 300
```

### Claude Code

```powershell
claude mcp add cubase -- "C:\path\to\cubase-mcp\.venv\Scripts\python.exe" -I -m cubase_mcp --profile full
```

> 请勿同时运行两个 MCP 服务实例控制同一个 Cubase 宿主。

### 命令行参数与环境变量

| 参数 / 环境变量 | 默认值 | 说明 |
| --- | --- | --- |
| `--profile` | `full` | 工具暴露档位：`core`（49 项）、`full`（81 项）或 `maintenance`（84 项） |
| `--mailbox` / `CUBASE_BRIDGE_ROOT` | `%LOCALAPPDATA%\Cubase MCP\cubase-internals` | 本地通信邮箱目录（须与运行 Cubase 的 Windows 账户一致，避免放在同步盘或共享盘） |
| `--timeout` | `6.0` | 单次原生桥请求超时秒数 |
| `--media-root` | *（无）* | 授权的本地 WAV 采样目录（可重复指定） |
| `--sound-root` / `CUBASE_MCP_SOUND_ROOTS` | 标准 VST3 Presets 目录 | 供 `media_search` 与 `instrument_preset_load` 检索的额外音色目录（可重复指定） |
| `--state-dir` | 本地默认目录 | SQLite 持久写入恢复日志目录 |
| `--project-id` | *（无）* | 将宿主工具锁定到 `project_overview` 返回的特定工程会话 ID |
| `--project-output-root` | *（无）* | 授权的工程另存副本输出目录 |
| `--cubase-exe` / `CUBASE_EXE_PATH` | 自动探测 | 供 `cubase_launch` 使用的 `Cubase15.exe` 路径 |
| `--background-only` | `false` | 禁用可能弹出窗口的操作（`plugin_load`、`audio_import` 及旧式另存为） |
| `CUBASE_MCP_EMPTY_TEMPLATE` | `%LOCALAPPDATA%\Cubase MCP\templates\empty.cpr` | 供 `project_create` 使用的空白 `.cpr` 模板路径 |
| `CUBASE_MCP_SYNTH_HOST` | *（未设置）* | 指向本地构建的 `host.json`，用于启用离线 VST3 试听与 Init 建音色 |

---

## MCP 接口能力总览

### 工具档位（Profiles）

| 档位 | 工具数 | 适用场景 |
| --- | ---: | --- |
| `core` | 49 | 精简上下文，覆盖日常编曲、混音、插件、自动化与导出 |
| `full` *（默认）* | 81 | 完整制作能力，含合成器音色编辑、Kontakt 8、单音表情、MIDI 车道与 SMF 交换 |
| `maintenance` | 84 | 在 `full` 基础上增加 `cubase_ui`、`cubase_window_capture` 和 `cubase_command` 维护入口 |

### 工具分类速览

| 领域 | 代表工具 | 数量 |
| --- | --- | ---: |
| **工程与会话** | `cubase_status`、`cubase_launch`、`project_create`、`project_overview`、`arrangement_read`、`project_save`、`project_switch`、`undo_edit` | 11 |
| **走带与速度** | `transport_read`、`transport_control`、`tempo_edit`、`time_signature_edit`、`markers_edit` | 5 |
| **轨道、片段与音频** | `tracks_create`、`track_organize`、`track_preset`、`part_create`、`part_duplicate`、`parts_glue`、`audio_event_read`、`audio_event_edit` | 16 |
| **MIDI 与表情控制** | `midi_read_notes`、`midi_add_notes`、`midi_compose`、`midi_transform_notes`、`midi_add_controls`、`note_expression_edit`、`expression_map`、`smf_file_exchange` | 18 |
| **混音、路由与自动化** | `mixer_read`、`mixer_meters_read`、`mixer_edit`、`routing_set`、`mixer_send_edit`、`sidechain_connect`、`channel_strip_edit`、`automation_edit` | 14 |
| **插件、合成器与 Kontakt** | `plugins_search`、`plugin_load`、`plugin_parameters_read`、`plugin_parameters_set`、`instrument_preset_load`、`synth_patch`、`kontakt_rack` | 10 |
| **采样、导出与批处理** | `media_search`、`mediabay_cache_search`、`audio_import`、`audio_export_render`、`wav_export_verify`、`cubase_batch` | 7 |
| **界面维护（`maintenance` 档）** | `cubase_ui`、`cubase_window_capture`、`cubase_command` | 3 |

完整 81 项 `full` 模式输入 Schema 见 [docs/tools.full.json](docs/tools.full.json)，详细分类索引见 [docs/TOOLS.md](docs/TOOLS.md)。

### MCP 资源（8 项 Resources）

| URI | 说明 |
| --- | --- |
| `cubase://status` | 原生桥连接状态、进程 PID、构建 ID、能力标识与当前工程 |
| `cubase://project/overview` | 工程快照：速度、拍号、走带、轨道、混音通道、插入与当前选区 |
| `cubase://project/mixer` | 混音器推子、声像、静音、独奏与自动化读写状态 |
| `cubase://project/arrangement` | 分页编排时间线，包含 MIDI 片段与音频事件的音乐位置 |
| `cubase://part/{part}/notes` | 指定 MIDI 片段内的全部音符（支持 ID 或唯一名称） |
| `cubase://channel/{channel}/strip` | 指定通道的 Cubase 通道条（插槽 `0..5`）与关键参数 |
| `cubase://capabilities` | 实时原生桥构建 ID 及已解锁的原生能力标志 |
| `cubase://guide/quickstart` | 面向 Agent 的工作流指南（坐标系、`C3=60` 音高规则与安全编辑闭环） |

### MCP 工作流提示词（6 项 Prompts）

| Prompt 名称 | 用途 |
| --- | --- |
| `compose_midi_part` | 检查工程、创建或选中 MIDI 片段、编写带表情的音符与 CC 并核对读回 |
| `arrange_chord_progression` | 使用 `midi_compose` 编排多轨协调的和声进行（和弦、贝斯、铺底/琶音、鼓） |
| `inspect_and_revise` | 审阅现有 MIDI 片段，修正错音与时值、清理杂音并细化力度动态 |
| `mix_and_automate` | 平衡通道音量、插入效果器、配置发送与侧链并绘制自动化曲线 |
| `master_loudness_check` | 采集实时通道峰值与总输出 LUFS / True Peak，迭代校准响度目标 |
| `export_and_verify_master` | 执行无窗口混缩或就地渲染、核验 WAV 完整性并安全另存工程备份 |

---

## 自然语言指令示例

接入客户端后，你可以直接这样向 AI 助手下达指令：

- *“检查 `cubase_status`，新建一个 90 BPM、名为 `FirstStudy` 的工程，建一条 `Piano` MIDI 轨并写入 4 小节带延音踏板（CC64）的和弦进行。”*
- *“把 `Piano` 轨第 2 小节的片段复制到第 6 小节，连同所有 CC64 延音事件一起复制，再分别读回核对有没有漏点。”*
- *“给 `Room Dry` 通道的第 3 路发送写自动化，从 2:1 的 `-26 dB` 拉升到 3:1 的 `-8 dB`，并把对应 FX 返回轨涂成调色板第 12 号颜色。”*
- *“从 Init 初始化一颗 Serum 2 音色，将 ENV 1 的 Release 设为 `85ms`、Sustain 设为 `-19 dB`，另存后与 Init 渲染一段等响 A/B 对比试听。”*
- *“查看当前选中轨道上的 Kontakt 8 机架，列出所有已加载槽位、快照以及 MIDI 路由配置。”*
- *“将 `Kick` 和 `Snare` 通道从第 1:1 到 9:1 导出为独立的 24-bit WAV 分轨，并校验输出文件完整性。”*

---

## 可选扩展

以下两项扩展**默认关闭**，需在本地自行准备 [Steinberg VST 3 SDK](https://github.com/steinbergmedia/vst3sdk) 后编译启用：

- **[离线 VST3 合成器宿主](extensions/synth-host/README.md)**（`PatchDesk.exe`、`Wire.exe`、`NexusGraph.exe`）—— 无需启动 Cubase，即可配合 `synth_patch` 完成隔离的 Init 音色生成、插件重载验证、原生参数显示值查询与等响离线试听。
- **[实时音频回听扩展 Cubase Listen](extensions/codex-listen/README.md)**（`CubaseListen.vst3`）—— 按需启用的 VST3 音频采点插件与独立入口（`codex_listen.py`），用于抓取真实总线乐句音频及等响 A/B 试听对照。

---

## 文档导航

| 文档 | 内容说明 |
| --- | --- |
| [docs/TOOLS.md](docs/TOOLS.md) | 全部 84 项工具、8 项资源与 6 项提示词的完整参考索引 |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | 请求生命周期、三层架构与并发响应设计 |
| [docs/STDIO-CLIENT.md](docs/STDIO-CLIENT.md) | Python 连续调用客户端（`scripts/client.py`）、JSON 批处理、音乐输入语法与精简回执 |
| [docs/SYNTH.md](docs/SYNTH.md) | 合成器音色编辑指南（Serum 2 / Vital / Phase Plant / Spire / NEXUS） |
| [docs/PAGING.md](docs/PAGING.md) | 大工程分页读取（`arrangement_read`）与原生桥能力标志 |
| [docs/INTERACTION.md](docs/INTERACTION.md) | 多通道分轨导出与大工程交互响应 |
| [docs/TESTING.md](docs/TESTING.md) | 离线单元测试、实机核验流程与脱敏反馈清单 |
| [docs/UPGRADE-1.3.md](docs/UPGRADE-1.3.md) | v1.3.x 更新日志、Kontakt 8 用法及升级/回退步骤 |
| [docs/VALIDATION.md](docs/VALIDATION.md) | 验证矩阵与参考延迟基准数据 |
| [native/README.md](native/README.md) | Windows x64 原生桥（`CodexMultiBridge.dll`）本地构建与校验指南 |
| [native/INSTALL.md](native/INSTALL.md) | 原生桥安装、连通性核验、升级与安全卸载步骤 |

---

## 安全与使用约定

- **本地可信边界**：Cubase MCP 具备实际工程编辑、插件控制与文件导出权限，请仅接入受信任的本地 MCP 客户端，并确保 Cubase 与服务端在同一 Windows 账户下运行。
- **保护配置与本地路径**：不要将通信邮箱目录（`%LOCALAPPDATA%\Cubase MCP\cubase-internals`）放在同步盘或共享盘；提交公开 Issue 时请移除配置文件、绝对路径、原始日志、工程文件、商业预设与音频。
- **模型数据流向**：工程元数据，以及在显式启用后获取的截图或音频片段，可能通过 MCP 客户端发送给所用的模型服务。请仅在有权使用的素材上操作。
- **不确定先核查再重试**：编辑前先通过 `project_overview` 或 `arrangement_read` 获取实时 ID，切换工程后重新读取；若写入超时或返回 `result_unknown`，请先查询宿主实际状态，避免重复提交。

---

## 反馈与交流

欢迎使用中文或英文在 [GitHub Issues](https://github.com/XDSK-Phase/cubase-mcp/issues/new/choose) 提交问题反馈或功能建议。公开帖中请勿包含账号密钥、本机绝对路径、完整日志、工程文件、商业音色或未授权音频。

---

## 法律声明与许可

本仓库以**源码公开（Source-Available）**形式提供审阅与本地使用，**未对整个项目授予通用开源许可**。Cubase 与 VST 为 Steinberg Media Technologies GmbH 的注册商标。本项目独立开发，与 Steinberg、Yamaha 及提及的插件厂商无隶属关系，亦未获其背书。

构建或安装前请完整阅读 [NOTICE.md](NOTICE.md)。
