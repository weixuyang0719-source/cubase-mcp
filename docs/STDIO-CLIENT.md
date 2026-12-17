# 本地连续调用和盲测

在已安装项目依赖的仓库根目录运行。常规 MCP 客户端已有长连接，可以直接调工具。单独编写 Python 试用脚本时，`scripts/client.py` 可让同一个脚本里的多次调用复用一次 full 握手。它使用当前仓库里的服务端，脚本正常退出会关闭连接。

只看契约时运行下列命令。它会在指定目录写入或更新 `tools.json` 和 `instructions.txt`，只做握手和枚举。

`tools.json` 的根对象按工具名存放定义。解析为 `tools` 后，用 `tools["midi_add_notes"]["inputSchema"]` 取得音符写入参数。导出的 `instructions.txt` 会在原始握手说明前加一行用法提示。MCP 握手内容保持原样。

```powershell
python -B scripts/client.py list --export "$env:TEMP\cubase-contract"
```

在已知邮箱目录下运行真实请求时，可通过 `--mailbox`、Python 构造参数 `mailbox` 或环境变量 `CUBASE_BRIDGE_ROOT` 指定。优先使用显式参数。下例在主机已打开工程时读取工程身份。

```python
from scripts.client import call

status = call("cubase_status")
if status.get("active_project"):
    print(call("project_overview", identity_only=True))
```

也可以使用 `with Client(mailbox=directory, log=journal_path) as client:` 和 `client.call(...)`。多个需要前后结果的步骤放在同一 Python 进程里。每次用终端另启一个脚本，都会重新握手。把 `client.py` 单独复制给试测者后，可以从同目录 `from client import call`，用 `CUBASE_MCP_SOURCE` 或 `--source` 指向可信的服务端仓库根目录，也可以直接使用已安装的包。

## JSON 和计时

`python -B scripts/client.py jobs.json` 接受一个工具请求或一组顺序请求。用 `-` 可从标准输入读取 UTF-8。Windows 路径建议用正斜杠，或通过 Python 传入字符串，让 JSON 库做转义。输入文件可带 UTF-8 BOM，解析失败时整份文件都不会发出。

```json
[
  {"tool": "cubase_status", "args": {}},
  {"tool": "project_create", "args": {"list_templates": true}}
]
```

数组按顺序逐次调用，遇到工具错误或未确认的写入会停下。保留已完成的写入，不会重新提交请求。需要引用前一步结果、主动跳过失败依赖等行为时，用服务端 `cubase_batch`。自动化脚本遇到断线或未决写入时，先查实际状态。

默认不写日志。显式指定 `--log`、`Client(log=...)` 或 `CUBASE_MCP_LOG` 可向本地 JSONL 追加记录。`startup_ms` 是子进程启动到握手的耗时，`elapsed_ms` 是每个工具请求的往返时间。两者均不能判断画面停顿。日志含完整参数、回执和可能的个人文件路径，请只留在本地。

## 直接表达音乐意图

以下是独立片段。音符示例假设当前工程有名为 Keys 的 MIDI 轨，发送示例假设 Room Dry 的第三路已接好。把所需调用放入同一个 `with Client(...) as client` 即可复用握手。

```python
client.call("midi_add_notes", track="Keys", notes=[
    {"start": "2:5", "pitch": "sci:D4", "duration": "1/8", "velocity": 80},
    {"start": "2:6", "pitch": "sci:F4", "duration": "1/8", "velocity": 68},
])
```

上例按 6/8 计拍，写在第二小节最后两个八分音符上。`sci:D4` 和 Cubase 的 `D3` 都是 MIDI 62。没写前缀时沿用 Cubase 音名。`duration` 可用于新增和局部修改，支持 `1/8T`、`1 bar` 等写法。旧的 `duration_beats` 仍以四分音符为单位，`duration_ticks` 仍按原始 tick 处理。

```python
client.call("automation_edit", channel="Room Dry", send_number=3, action="add_points",
            points=[{"position": "2:1", "db": -26}, {"position": "3:1", "db": -8}])
lane = client.call("automation_read", channel="Room Dry", send_number=3)
```

`send_number` 与 MixConsole 一样从 1 数到 8。第三路的旧键 `send2_level` 仍可使用，两个参数指向不同通道时会在写入前报错。`automation_read`、`automation_edit` 和 `project_create` 均可传 `detail=True` 查看原始细节。

确认当前工程是要保存的有路径工程后，使用 `client.call("project_save", mode="save", project_id=project_id)` 原位保存。`project_id` 可从 `cubase_status` 获得。`headless_save` 保持兼容。省略模式仍沿用 `save_copy`，需要提供副本文件名。

## 只看数量、ID 和例外

`midi_add_notes`、`midi_add_controls`、`midi_add_lane_points` 及 `cubase_batch(steps=...)` 允许指定 `receipt`。默认 `"full"` 保留完整事件。`"ids"` 给出 `added_count` 和按返回顺序排列的 `added_ids`。`"summary"` 给出数量。两者都保留请求编号、批次以及带偏差或新字段的 `event_details`。部分完成、结果未知、回执待定及事件 ID 缺失或重复时，保留原结果。

```python
client.call("cubase_batch", receipt="ids", steps=[
    {"id": "m", "tool": "midi_add_notes", "args": {
        "track": "Keys", "notes": [{"start": "1:1", "pitch": 60,
                                     "duration": "1/4", "velocity": 78}]}},
    {"tool": "midi_edit_notes", "args": {"part": "${m.part_id}",
        "edits": [{"id": "${m.added.0.id}", "velocity": 82}]}},
])
```

后续步骤始终能引用完整的 `added`。步骤的 `args.receipt` 可覆盖整个批次的选择。需要自选字段时用 `fields`。调整回执只改变返回的文本量。

## 声像、FX 轨道和倍率

- `mixer_read(channel="Dry", fields=["pan"])` 与 `mixer_edit(edits=[{"channel":"Dry","pan":0.38}])` 使用同一组 0 到 1 的数，0.5 居中。两个入口均接受 `pan_normalized`。同时传两个不同值会提示冲突。
- `track_organize(action="set_color", track=fx_track_id, palette_index=12)` 可直接指定 FX 返回轨。示例中的 12 须在工程调色板内。同名时传目标 ID。`track_organize(action="read_color", tracks=[fx_track_id, folder_id])` 可选读原生分配的索引，空值表示没有读到已分配索引。文件夹继承和最终画面颜色由 Cubase 决定。
- 当参数显示倍率时，`{"parameter_id":"BassMult","display":"0.65 X"}` 设为绝对 0.65 倍。`{"parameter_id":"BassMult","factor":2}` 乘当前值，结果为 1.30 倍。时间和频率等参数仍可写 `"2x"` 表示翻倍。若插件只格式化当前值，静态参数按原有可恢复探针处理。只读自动化转换无法获取目标显示值时，仍可直接指定 `normalized`。
