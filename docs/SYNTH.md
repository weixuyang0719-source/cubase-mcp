# 用 synth_patch 改一颗音色

有现成预设时可以直接给文件路径。只做文件编辑时，无需启动 Cubase 或构建离线宿主。仓库不分发插件、预设、波表或采样库。

## 直接从 Init 开始

主分支在 v1.3.1 后支持通过 [PatchDesk](../extensions/synth-host/README.md) 获取本机新实例的初始状态。插件可能配置了自己的启动音色。整套操作无需打开音乐工程，也不会重置选中的乐器。

下面这一个作业会启动 Serum 2、修改 ENV 1 并另存。可直接作为 `synth_patch` 参数。

```json
{"jobs":{"action":"edit","plugin":"Serum 2","source":"init","edits":[{"op":"set","target":"ENV 1","params":{"Release":"85ms","Sustain":"-19 dB"}}]}}
```

- 省去 `source` 和 `track` 时，`inspect`、`edit`、`params` 和 `audition` 也可直接传 `plugin`。明确的文件、轨道、命名音色或编辑器来源继续按原语义处理。`source="init"` 不与 `track` 混用。
- 只保存初态可用 `{"action":"init","plugin":"Vital"}`。不填 `output` 时自动生成新路径。接着改同一颗音色，请把 `results[0].output` 作为下一次的 `source`。重新传 `init` 会从新实例开始。
- `{"action":"guide","plugin":"Phase Plant"}` 的 `workflow.init` 提供保存、检查、编辑、试听示例。空白 Phase Plant 需要生成器和输出。Spire 的示例使用 `parameters`，Nexus 使用第一层的 ARP。每个插件的启动信息可在 `init_module` 查看。
- 在 `audition` 里用 `against="original"` 对比本次起点，或用 `against="init"` 将文件与插件启动状态比较。同一次试听中同一插件的各个 Init 变体共享一份原始状态。`reload_check=true` 可额外检查重载结果。仅在要进入工程时才用 `apply` 并指定轨道。

要连续操作，可用 `cubase_batch` 在一步里引用刚另存的预设。以下示例从 Init 做音色，再以同一段 MIDI 与启动状态对照。

```json
{"steps":[
  {"id":"patch","tool":"synth_patch","args":{"jobs":{"action":"edit","plugin":"Serum 2","edits":[{"op":"set","target":"ENV 1","params":{"Release":"85ms"}}]}}},
  {"tool":"synth_patch","args":{"jobs":{"action":"audition","source":"${patch.results.0.output}","against":"init","bpm":120,"notes":[{"pitch":60,"position":0,"length":360,"velocity":90}]}}}
]}
```

## 先确认运行条件

| 目标 | 使用方式 | 需要什么 |
| --- | --- | --- |
| 查看示例和能力范围 | `guide`、`capabilities` | Python 客户端。能力列表描述实现范围，未探测本机插件。 |
| 改结构化预设 | `inspect`、`plan`、`edit`、`compare` | 支持的 Serum 2、Vital、Phase Plant 文件。`display_query` 等插件读回选项需要离线宿主。 |
| 生成原始波表扫描或 ARP MIDI | `search`、`preview`、`arp` | 自有 WAV 或 MIDI 步进描述。MIDI 文件可单独生成。 |
| 插件重载、离线试听、原生窗口 | `reload_check`、`audition`、`editor`、`editor_result`、文件模式 `params` | [可选合成器宿主](../extensions/synth-host/README.md)、本机已授权 VST3、预设引用的素材。`editor` 会打开窗口。 |
| 改 NEXUS 内部层、FX、路由、宏和 ARP | `inspect` 或 `edit` 配合相应字段 | NexusGraph 和受支持的 NEXUS 5 界面。外部 Snap Heap 链使用 `wire` 和 Wire 辅助程序。 |
| 读写工程实例 | `track`、`@selected`、`snapshot`、`apply`、`restore`、轨上 `params` | 配套 Cubase 桥与相应插件。读回宿主轨道前请先确认活动工程。 |

有 Python 环境后，可以直接从仓库根运行下列测试。临时文件全部由测试生成，拦截子进程启动。

```powershell
python -B -m unittest discover -s tests -p test_synth_preview.py -v
```

## 文件局部编辑

下面是传给 `synth_patch` 的 JSON 参数。`jobs` 可以是单个对象或列表。将示例路径换为本机绝对路径，输出使用新文件名。按 `results[].index` 查看各项结果。部分任务失败时，已经生成的文件可能仍然有效，不要整组重发。

```json
{
  "jobs": [
    {"action":"guide","plugin":"Vital"},
    {"action":"inspect","source":"<before.vital>","fields":["env_times_ms","active_fx"]},
    {"action":"edit","source":"<before.vital>","output":"<after.vital>",
     "edits":[{"op":"set","params":{"env_1_release":"85ms"}}],
     "fields":["env_times_ms","active_fx"]},
    {"action":"compare","source":"<before.vital>","against":"<after.vital>"}
  ]
}
```

`file_roundtrip=true` 表示文件能重新解析且对应字段已比较。若需确认插件能接收修改，可在 `edit` 中加入 `"reload":true`。缺少辅助程序时文件仍可能是 `saved`，此时检查 `plugin_verified` 和 `reload.status`。单独执行 `reload_check` 可查看 `settings_match`、`readback_differences` 和 `readback_scope`。插件可能重写默认值或忽略参数，文件字节、参数读回和声音各自需要不同的证据。

Serum 2 的同一个动作写作下例。要先看预期差异，可将 `edit` 改成 `plan` 并去掉 `output`。若在意两步之间的文件变化，将 `inspect` 返回的 `revision` 放入编辑任务。

```json
{
  "jobs": {
    "action": "edit",
    "source": "<before.SerumPreset>",
    "output": "<after.SerumPreset>",
    "edits": [
      {"op":"set","target":"ENV 1","params":{"Release":"85ms"}}
    ]
  }
}
```

- 通过 `{"action":"search","query":"Bell","roots":["<Tables 文件夹>"]}` 按名称查找波表。`edits` 中可用 `{"op":"wave","target":"WT A","query":"Bell","roots":["<Tables 文件夹>"]}`。唯一匹配时默认嵌入，重名时请传 `path`。`embed=false` 时使用插件可解析的 `root`，通常为 Serum 的 Tables 文件夹。`preview` 只扫描原始 WAV。
- Phase Plant 使用 `.vstpreset` 或 VST 状态 ZIP。遇到旧二进制 `.phaseplant` 时，先在插件里加载并导出受支持的状态。波表层须单独试听，其他层有声仍可能掩盖缺失的资源。
- Spire 有限的标签与单位来自特定版本的参数校准。文件和轨上公开参数使用 `params`。未覆盖的控件保留 `normalized` 路径，请核对实际读回。
- NEXUS 可直接传自己的 `.vstpreset` 或受支持的 NEXUS 5 用户 `.fxp` 作为文件输入。若已有用 `bank` 构建的清单，使用 `rack_bank` 路径和 `rack_from` 精确名称。可选别名 `@nexus` 和 `@iris` 分别通过服务端环境变量 `CUBASE_MCP_NEXUS_BANK` 和 `CUBASE_MCP_IRIS_BANK` 指定本机清单绝对路径。没有内置曲库。`arp` 生成 MIDI 后不会自动导入插件。`native=true` 对应原生 `.nap` 文件，`install_as` 会向用户库写入新文件。

## 用同一段音符试听

按[构建说明](../extensions/synth-host/README.md)为 MCP 服务进程配置 `CUBASE_MCP_SYNTH_HOST`，值为受信任的本机 `host.json` 绝对路径。变量仅供服务端配置。清单或程序摘要不匹配时会拒绝启动相应辅助程序，纯文件编辑可继续。

```json
{
  "jobs": {
    "action": "audition",
    "source": "<after.vital>",
    "against": "<before.vital>",
    "output": "<comparison.wav>",
    "bpm": 120,
    "notes": [{"pitch":60,"start_tick":0,"duration_ticks":360,"velocity":90}],
    "tail_seconds": 2,
    "match_loudness": true
  }
}
```

先播放参考，再播放改后版本。查看 `rendered` 下的 `raw_peak`、`raw_lufs`、`gain_db`、`silent`，并核对实际返回的 `match_loudness`。这条路径只渲染独立乐器的主输出，默认每四分音符 480 tick，固定 BPM。不会重放工程的速度图、轨道自动化、插入链、完整 CC 序列或弯音。自由运行调制可能让相同音符的两次结果不同。

## 轨上操作

在一次性测试工程中，可对已加载的乐器轨执行 `{"jobs":{"action":"snapshot","track":"@selected"}}`，保留 `before.path` 和 `instance.plugin_id`。`apply`、`restore` 和携带写入参数的轨上 `params` 会提交到工程。指定多轨时用 `track` 列表，输出路径使用 `{i}`。只要目标是原实例，恢复快照可以使用下例。

```json
{
  "jobs": {
    "action": "restore",
    "track": "<原乐器轨 ID>",
    "plugin_id": "<instance.plugin_id>",
    "source": "<before.path>"
  }
}
```

快照只覆盖相应插件状态。工程插入链与宿主自动化需分别核实。遇到未确认的写入、对话框或实例变化，请先查看实际状态，避免重复提交。此移植版的离线测试没有验证实际插件的声音、窗口、授权或 Cubase 工程写入。

## Serum 2.0.20 的包络电平

```python
units = client.call("synth_patch", jobs={
    "action": "capabilities", "plugin": "Serum 2", "options": "env_levels"})
plan = client.call("synth_patch", jobs={
    "action": "plan", "source": str(my_serum_preset),
    "edits": [
        {"op": "set", "target": "ENV 1", "params": {"Sustain": "-19 dB", "Release": "85ms"}},
        {"op": "set", "target": "ENV 2", "params": {"Sustain": {"display": "14%"}}},
    ]})
```

`my_serum_preset` 指已有预设文件。上述两例指定面板值。ENV 1 的 Sustain 上限是 0 dB，ENV 2–4 按百分比显示。预设原始值的范围都是 0 至 1。为兼容旧调用，裸字符串 `"14%"` 仍表示原始值 0.14，面板在 ENV 1 约为 −34.2 dB，ENV 2–4 为 2%。裸数 14 在预演时提示越界，工具不会替你改成 0.14。预演不写文件，也不要求每次编辑之前运行。

预演的 `estimated_display` 是估计值。需要实读时，安装了配套离线宿主的环境可对输出文件请求 `action="reload_check"` 和 `display_query="Sustain"`，查看 `instance_display`。控制器读数与预设数据可能有差异。Vital 1.5.5、Phase Plant 2.3.0 的包络也有相应边界提示，各自沿用插件原生数值。
