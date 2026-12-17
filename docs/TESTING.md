# 外部试测指南

先挑一项你日常最常做的操作，用自己的步骤试一次，记下哪里犹豫、等了多久、结果是否符合预期。再用下方固定案例对照。首次反馈只报一个清晰的问题就有用。

## 无宿主测试

在仓库根目录、已按 README 安装 Python 依赖的环境中运行。

```powershell
python -B -m unittest discover -s tests -v
```

当前主分支的主套件共 347 项。工具清单测试在进程内注册 `core`、`full`，用模拟对象检查枚举时没有调用宿主。其余测试使用构造的音符、拍号、路由菜单和 MediaBay 返回值。无需启动 Cubase、连接桥接邮箱或准备插件。通过这些用例只能说明 Python 层行为符合预期。

| 文件 | 重点 |
| --- | --- |
| `test_musical_time.py` | MIDI 音名、拍号切换、临界点进位、显示精度与原始 tick、自动化时间 |
| `test_part_copy.py` | 踏板松开丢失或被重复踩下替代、读回前换工程、写入结果未知 |
| `test_tool_contracts.py` | 工具可见性、批量参数、同名编组和过期菜单 |
| `test_mediabay.py` | 搜索短暂忙、旧列表、多语言路径、用户改变选择或打开弹窗 |
| `test_d92_audio_batch.py` | 大编排读回、文件导入、批量复制、跨工程及提交结果不明 |
| `test_d93_channels.py` | 按通道导出、通道去重、真实选区语义、任务中断和用户改动 |
| `test_d94_interaction.py` | 轨道身份歧义、参数改名、跨页一致性与自动化读回 |
| `test_arrangement_detail.py`、`test_instrument_slots.py` | 1,200 个音频事件与 129 个 MIDI 块，槽位开关、批量及分页 |
| `test_manual_capture.py`、`test_transport_handover.py` | 用户菜单、手动定位和部分完成 |
| `test_preview_contracts.py`、`test_synth_preview.py` | 预期实例、最小环境、预设局部编辑和辅助程序 |
| `test_kontakt_d129.py`、`test_joint130.py` | 合成的机架与乐器文件、槽位、控制及路由 |

另有 37 项可选监听测试。运行 `python -B -m unittest discover -s extensions/codex-listen/tests -v`。合成信号和模拟邮箱足以运行这些测试，无需装载监听插件。

本轮请先按[1.3.1 试测清单](UPGRADE-1.3.md)检查 MIDI 回执、FX 着色和插件单位，再按[响应速度与多通道导出](INTERACTION.md)做大小工程对照。

## 实机测试前

以 Windows 上 **Cubase Pro 15.0.30** 为目标。先按 README 核对安装要求和具体构建，版本不匹配或桥接未就绪时，只做上面的离线测试。无需为试测关掉版本检查。先保存并关闭个人工程，使用单独的新目录和可丢弃空工程。启动 `full` 配置，调用 `cubase_status` 核对连接、构建 ID，再用 `project_overview` 确认活动工程确实是测试工程。保持停止播放，基础案例无需音源或 MIDI 硬件。

如遇 `result_unknown`、未释放的回执、非预期弹窗或工程切换，先停止写操作并记录结果。先看 Cubase 实际状态，避免重发创建、重复装载或自动关闭窗口。

<a name="midi-copy"></a>

## 固定案例 · 复制一小节 MIDI

新建 4/4、120 BPM 空工程，首小节为 1。以下给出 **工具名和输入参数**，请按顺序逐条执行。将 `<track>`、`<part>` 分别替换成真实返回的轨道 ID、原始 Part ID。以工程起点为时间原点，每四分音符 480 tick。

```text
tracks_create       {"tracks":[{"kind":"midi","name":"Test MIDI"}]}
part_create         {"track":"<track>","name":"Source","start":"2:1","end":"3:1"}
midi_add_notes      {"part":"<part>","notes":[{"pitch":"C3","start":"2:1","duration_ticks":240,"velocity":95},{"pitch":"E3","start":"2.1.3.0","duration_ticks":120,"velocity":79,"channel":2}]}
midi_add_controls   {"part":"<part>","controls":[{"controller":64,"value":127,"position":"2:1"},{"controller":64,"value":0,"position":"tick:2580.125"}]}
part_duplicate      {"source_part":"<part>","target_track":"<track>","name":"Copy","start":"3:1","include_controls":true}
```

在原块和副本上分别调用 `midi_read_notes`、`midi_read_controls`，传入各自的 `{"part":"…"}`。同时打开 Cubase 编辑器核对。检查副本 ID 是否独立、原块是否保持原样。两块应各有两音和两个 CC64 点，音长、力度、通道不变。

| 事件 | 原始 tick | 副本 tick |
| --- | ---: | ---: |
| C3 · 通道 1 | 1920 | 3840 |
| E3 · 通道 2 | 2160 | 4080 |
| CC64 踩下 · 值 127 | 1920 | 3840 |
| CC64 松开 · 值 0 | 2580.125 | 4500.125 |

小数位置请对照读回的 `project_tick` 和宿主映射结果。界面的拍格显示可能取整。若副本缺控制点却报成功，请保留返回的计数与读回差异。

## 任选一项交叉验证

- **用户与助手同时操作**　打开原生“另存为”窗口，调用一次只读 `project_overview`。窗口应保持打开，记录工具是否提示忙。完成后由你手动取消。
- **批量与单条对照**　建立两个带音量自动化的轨道，分别用 `track_organize` 的 `scope` 取 `selection`、`tracks` 或 `all` 测试 `show_used_automation` 和 `collapse_automation`。记录受影响轨道、R/W 和点数，显示操作应保持音乐数据不变。
- **同名编组**　如有自己制作的含编组多轨预设，先手工加载一次作对照。在另一空工程用 `track_preset` 搜索，再用一次 `load` 传两个相同完整路径。对每套分别用 `inspect` 传入对应的 `preset`、`track_ids`、`channel_ids`。核对两组内部路由、插入效果和独奏隔离。记录第一次和再次搜索的耗时。
- **界面响应**　在空工程和你自己生成的多轨测试工程各运行一次 `project_overview`。调用期间拖动时间线，分别记录工具总耗时、界面最长连续停顿。注明是观察估算还是测量值。
- **原生撤销**　在可丢弃工程中用 Cubase 的撤销和重做，记录原生历史中有几步，每步实际改变哪些对象。

## 反馈模板

打开[试测反馈](https://github.com/weixuyang0719-source/cubase-mcp/issues/new?template=field-test.md)，每个问题单独记录。公开文字只保留复现所需字段，删去账号、个人目录、素材路径、序列号和密钥。请勿上传完整日志、转储、商业音色、音频或音乐工程。如果测试过程中遇到未知写入结果，描述最后一次观察即可，无需重试。

```text
仓库提交 / Windows / Cubase 完整版本 / Python / MCP 客户端及配置
原生构建 ID / 工程规模 / 是否播放 / 是否切到后台
我原本想完成的操作
最少复现步骤与脱敏参数
预期结果
实际回执及 request_id
Cubase 界面或独立读回的结果
复现次数 / 总耗时 / 最长界面停顿
最希望简化的一步
```
