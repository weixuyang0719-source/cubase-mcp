# 公开试测说明 · Public test notice

本项目独立开发，目标是让 MCP 客户端与用户自己安装的 Cubase 互操作。原生桥使用通过逆向分析识别的非公开接口。请先阅读[构建说明](native/README.md)与[安装和移除步骤](native/INSTALL.md)。接口可能随版本改变，原生操作可能使宿主退出或改变工程。请使用合法安装和可丢弃的测试工程。

本仓库公开源码供审阅和本地试测。维护者未为整个项目授予通用开源许可。第三方软件、素材、商标及适用许可仍由相应权利人管理。Cubase、VST 是 Steinberg Media Technologies GmbH 的商标。本项目与 Steinberg、Yamaha 及提及的插件厂商无隶属关系，未获其背书。

This independent project uses undocumented interfaces identified through reverse engineering for interoperability. Use a licensed installation and a disposable project. The source is available for review and local testing. No general open-source license is granted for the project. Third-party rights and licenses remain with their respective owners. Cubase and VST are trademarks of Steinberg Media Technologies GmbH. This project is not affiliated with or endorsed by Steinberg, Yamaha or the plug-in vendors.

## 来源与依赖 · References and dependencies

- 可选监听和离线合成器宿主需要自行提供 [Steinberg VST 3 SDK](https://github.com/steinbergmedia/vst3sdk)。保留实际使用版本的许可与声明。SDK 的许可不代表对 Cubase 非公开接口的授权。
- [Vital 适配器](cubase_mcp/synth_vital.py)实现预设效果顺序的编码与解码，参照 [Vital 的公开实现](https://github.com/mtytel/vital/blob/main/src/synthesis/framework/utils.cpp)。[Kontakt 容器适配器](cubase_mcp/kontakt_codec.py)含与 [FastLZ](https://github.com/ariya/FastLZ) 格式兼容的 Python 逻辑。
- 插件适配器含互操作所需的实测参数、标识和相对路径，见 [Kilohearts 初始值](cubase_mcp/synth_snapins.py)。请自行提供相应插件和有权使用的资源。请勿上传插件文件、预设库或受限素材。
- Optional extensions require your own VST 3 SDK. Keep the notices for the SDK version you use. The links above identify the Vital and FastLZ format references and the Kilohearts parameter data. No DAW, plug-in binaries or commercial sound libraries are supplied.
