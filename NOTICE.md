# Legal Notice & Third-Party Acknowledgements / 法律声明与第三方说明

## English

### Independent Interoperability Project
**Cubase MCP** is an independent community project that enables Model Context Protocol (MCP) clients to interoperate with a user's own licensed installation of Steinberg Cubase.

The in-process native bridge uses undocumented interfaces identified through reverse engineering for interoperability purposes. Please review the [Native Bridge Build Guide](native/README.md) and [Installation & Removal Guide](native/INSTALL.md) before installing. Undocumented interfaces may change across Cubase updates, and in-process operations can crash the host or alter project files. Always use a licensed installation, maintain backups, and verify workflows on disposable projects.

### Source-Available Status (No General Open-Source License)
This repository makes source code publicly available for inspection and local use. **No general open-source license is granted for the project as a whole.** All rights not expressly granted remain reserved by the maintainer.

### Trademarks & Non-Affiliation
Cubase and VST are registered trademarks of Steinberg Media Technologies GmbH. Other product names, plug-in names, and trademarks mentioned in this repository remain the property of their respective owners. This project is not affiliated with, sponsored by, or endorsed by Steinberg Media Technologies GmbH, Yamaha Corporation, or any referenced plug-in vendor.

### Third-Party References & Dependencies
- **Steinberg VST 3 SDK**: The optional extensions (`extensions/synth-host` and `extensions/codex-listen`) require you to supply your own copy of the [Steinberg VST 3 SDK](https://github.com/steinbergmedia/vst3sdk). Retain and comply with the license and notices of the SDK version you build against. Licensing of the VST 3 SDK does not grant authorization over undocumented Cubase internal interfaces.
- **Format References**:
  - [cubase_mcp/synth_vital.py](cubase_mcp/synth_vital.py) implements preset effect-order encoding/decoding referencing Vital's public implementation ([utils.cpp](https://github.com/mtytel/vital/blob/main/src/synthesis/framework/utils.cpp)).
  - [cubase_mcp/kontakt_codec.py](cubase_mcp/kontakt_codec.py) contains Python decompression/compression logic compatible with the [FastLZ](https://github.com/ariya/FastLZ) format.
- **Interoperability Parameter Metadata**: Plug-in adapters (such as [cubase_mcp/synth_snapins.py](cubase_mcp/synth_snapins.py)) include measured parameter identifiers, calibration metadata, and relative paths required for interoperability.
- **No Third-Party Assets Distributed**: This repository supplies source code only. No DAW executables, prebuilt bridge binaries, plug-in binaries, commercial presets, wavetables, or sample libraries are included. Do not upload restricted or copyrighted third-party materials to issues or pull requests.

---

## 简体中文

### 独立互操作项目声明
**Cubase MCP** 为独立开发的社区项目，旨在让 Model Context Protocol (MCP) 客户端与用户自行合法安装的 Steinberg Cubase 实现互操作。

进程内原生桥依赖通过逆向分析识别的非公开接口。安装前请务必阅读[原生桥构建指南](native/README.md)与[安装与卸载说明](native/INSTALL.md)。非公开接口可能随 Cubase 版本更新而变化，宿主内操作亦可能导致程序异常退出或修改工程数据。请始终使用正版授权安装，提前做好备份，并优先在可丢弃的测试工程中验证。

### 源码公开说明（非通用开源许可）
本仓库公开源码仅供审阅与本地使用。**维护者未对整个项目授予通用开源许可。** 未明示授予的一切权利均由维护者保留。

### 商标与非隶属声明
Cubase、VST 为 Steinberg Media Technologies GmbH 的商标。仓库中提及的其他软件、插件与商标均归各自权利人所有。本项目与 Steinberg Media Technologies GmbH、Yamaha Corporation 及任何提及的插件厂商无隶属关系，亦未获其赞助或背书。

### 第三方参考与依赖
- **Steinberg VST 3 SDK**：可选扩展（`extensions/synth-host` 与 `extensions/codex-listen`）需由用户自行提供 [Steinberg VST 3 SDK](https://github.com/steinbergmedia/vst3sdk)，并保留与遵守所用 SDK 版本的许可及声明。SDK 许可不代表对 Cubase 非公开内部接口的授权。
- **格式参考**：
  - [cubase_mcp/synth_vital.py](cubase_mcp/synth_vital.py) 的预设效果顺序编解码逻辑参照了 [Vital 公开实现](https://github.com/mtytel/vital/blob/main/src/synthesis/framework/utils.cpp)。
  - [cubase_mcp/kontakt_codec.py](cubase_mcp/kontakt_codec.py) 包含与 [FastLZ](https://github.com/ariya/FastLZ) 格式兼容的 Python 编解码逻辑。
- **互操作参数元数据**：插件适配器（如 [cubase_mcp/synth_snapins.py](cubase_mcp/synth_snapins.py)）包含互操作所需的实测参数标识、校准信息与相对路径。
- **不分发第三方资源**：本仓库仅提供源码，不含 DAW 程序、预编译二进制、插件文件、商业预设、波表或采样库。请勿在 Issue 或 PR 中上传受版权或授权限制的第三方内容。
