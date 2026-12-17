# 可选扩展 · Cubase Listen

适合需要在 Windows 上让 Codex 听一段 Cubase 实际输出的测试者。基础工具可以独立运行。先用普通入口完成基础试测。这里的 VST3 是单独的效果器，只在接到需要试听的通道并显式开启时提供音频。不要把含有未授权人声或未发行音乐的信号发给模型。

## 本机构建

本目录仅含扩展源码。自行准备 Visual Studio x64 C++ 工具链、CMake 3.25+ 和本地 VST3 SDK。本次验证使用 SDK `v3.8.1_build_84`，提交 `3cdf9ca5d1f5b1b21e0a86832aa4abe55607bd96`，包括 base、cmake、pluginterfaces 和 public.sdk 子模块。请遵循 SDK 自身的许可。以下命令在本目录的开发者 PowerShell 中运行，先将 `VST3_SDK` 设为自己的 SDK 目录。生成器按本机 Visual Studio 版本选用。

```powershell
cmake -S . -B build -G "Visual Studio 18 2026" -A x64 "-DSDK=$env:VST3_SDK"
cmake --build build --config Release --target validator CubaseListen ListenHost
& .\build\bin\Release\validator.exe .\build\VST3\Release\CubaseListen.vst3
```

验证通过并退出宿主后，可将 `CubaseListen.vst3` 整个包放入自己的 VST3 扫描目录。若已有同名版本，先核对来源，避免覆盖。移除时先从工程中卸下，退出宿主再移走本次安装的包。ListenHost 仅用于开发验证。

## 专用入口

普通 stdio 入口不注册音频工具。要试用，请在单独的 Codex MCP 配置中使用**已装好本仓库包的 Windows Python** 直接启动本目录的 `codex_listen.py`，替换普通入口的 `-I -m cubase_mcp` 三个参数，保留其后的 profile 与邮箱参数。在这条专用配置的 env 里设置 `CUBASE_CODEX_LISTEN = "opt-in-v1"`。不要同时启动两个服务控制同一宿主。该入口依赖受支持的 Windows Codex 包身份和直接父进程，未匹配时只提供普通 MCP。

1. 在独立测试工程的目标输出插入 Cubase Listen，用 `audio_listen(action="status")` 读取实际来源。
2. 用 `on` 指定来源，播放合成测试音，再用 `get`。可选秒数、小节或 `start_ppq` 与 `end_ppq` 半开区间，单位是四分音符。
3. 报告跳转、重启或断流时保留诊断，重新取得一段连续播放。测试结束用 `off` 并移除插入。

输出可能包含真实总线音频及轨道信息。反馈只附自己生成的短测试音或匿名数值。状态查询、插件校验和完整回听是三项独立测试。

## 按乐句取回

在专用入口上选好来源并显式开启监听，先停播。在空闲的测试工程中调用以下参数。

~~~json
{"action":"phrase","source":"Stereo Out","start":"5:1","end":"9:1","preroll_seconds":0.25}
~~~

也可使用一组 ranges，或成对的 start_ppq 和 end_ppq。音频按工程位置取回，预滚不会放进目标乐句。请检查 status、restored 和诊断信息。遇到中断、切换工程或用户接管时，先检查实际播放状态。结束后关闭监听并移除测试插入。只需要读已录到的历史时用 get。

## 1.3.0 试听对照

同一范围先用 `pin="A", delivery="pin"`，第二次用 `pin="B", delivery="pair", match_loudness=true`。等响处理只衰减试听副本，原始音频和推子保留。静音、过短或无法匹配时查看 `loudness_matched` 和相应诊断。

多区间请求若在后续区间失败，已核实的录音仍可能随 `incomplete` 交付。按 `delivered_indexes` 确认实际交付的片段，另看 `restored` 和 `playback_may_be_active`。收到音频不能证明走带已恢复，请先查现场再决定下一步。
