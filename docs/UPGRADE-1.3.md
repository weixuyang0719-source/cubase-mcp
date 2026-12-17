# 1.3.1 更新和回退

## 从 1.3.0 升级

1. 备份客户端配置和旧版构建。保留 `v1.3.0` 以便回退。更新 Python 包，重新连接后枚举接口。普通 full 仍有 81 项。若只处理预设文件或运行离线示例，可跳过宿主安装。
2. 要直接为 FX 返回轨上色，请在自己的电脑上按[原生构建指南](../native/README.md)构建。空闲时正常退出 Cubase，按[安装说明](../native/INSTALL.md)切换桥。协作版标识从 `186d9d44222d88f8` 更新为 `580fc50bdfcf5aca`。回退时使用上一步保留的旧桥与客户端。
3. 可以先在临时工程建两条 FX 轨，按 ID 只给一条改色，再用 Cubase 撤销。用 `mixer_read(fields=["pan"])` 取同名声像字段。试用 `cubase_batch(receipt="ids", steps=...)` 比较大批量音符与 CC 的回执。见[调用示例](STDIO-CLIENT.md)。
4. Serum 2.0.20 的 ENV 1 Sustain 可写 `"-19 dB"`，ENV 2–4 的面板百分比可写 `{"display":"14%"}`。倍率参数的 `display="0.65 X"` 为绝对值，乘当前值用 `factor`。详见[音色操作](SYNTH.md)。

## 1.3.0 的变化

本次主要解决三件事。希望操作者能直接改音色和 Kontakt 机架，在别人换了插件时及时停下旧操作，在大工程里减少反复读取同一批对象的时间。

### 从 1.2.0 升到 1.3.0 的历史说明

- 只看源码或做离线试跑时，参照 [README](../README.md) 在新的虚拟环境安装 Python 包即可。`scripts/synth_roundtrip.py` 会核对连接上报的版本及文件读回。原有 79 个 full 工具全部保留，新增 `synth_patch` 和 `kontakt_rack`。
- 需要进入工程时，先备份现有客户端配置并保留旧版构建目录。在空闲时段按[构建](../native/README.md)和[安装](../native/INSTALL.md)更新桥。正常退出 Cubase 后再切换。原生版本检查以 `native/build/build.json` 为准。1.3.0 协作版的桥标识为 `186d9d44222d88f8`。
- 重新连接 MCP 服务。确认 `cubase_status` 中的桥标识，先用可丢弃的小工程试一次。可选的合成器辅助程序和监听扩展按各自说明启用。请勿让两个客户端同时控制一个宿主。
- 回退时先保存工作并正常退出宿主，按安装指南移除本次安装，恢复保留的旧桥和客户端。旧源码可从提交 `25a3742` 取回。保留自己的模板、采样、预设及配置。

## 一次小规模协作测试

1. 在测试工程载入一台乐器，调用 `plugins_read_slots(kind="instruments")`，记录它的 `plugin_id` 和槽位开关。手动换成另一台，重新读取。新实例和开关应符合工程现场。开关只描述状态，无法证明实际出声。
2. 用旧实例 ID 查询参数。与当前实例身份冲突时应提示刷新。移除指定插件时，`plugin_remove` 新增了可选的 `expected_plugin_id`。原生桥可在分发时检查目标，能力名为 `plugin_target_identity_v1`。若同一槽位复用了完全相同的身份令牌，单凭这些令牌无法辨认其整个生命周期。
3. 在一个短批次中手动改变走带位置或进入菜单。查看已完成、未发送和状态未知的步骤。让权后请重新看当前工程和走带。已提交的写入不会强行撤回，未知结果不会自动重放。宿主同步渲染和部分插件实例化仍可能占用前台。
4. 大工程请按[分页与事件详情](PAGING.md)另测。分别记下工具往返、窗口等待及是否有可听中断。请勿上传真实素材、个人路径或整份回执。

## 两个新增入口

**音色编辑**　参照[文件局部编辑](SYNTH.md)使用自己的 Serum 2、Vital 或 Phase Plant 预设。可直接选择文件、改一个参数、另存和比较。只有在需要重载或渲染时才配置[合成器辅助程序](../extensions/synth-host/README.md)。实际插件和音色库由测试者提供。

**Kontakt 8**　选中有 Kontakt 8 的乐器轨，用 `kontakt_rack` 调用以下参数。第一次只查已发布的信息，第二次再取机架状态。

```json
{"action":"inspect","track":"@selected","param_limit":16}
```

```json
{"action":"controls","track":"@selected","read_state":true,"param_limit":16}
```

可以传轨道 ID 列表。槽位按 1 起算，也可给唯一的完整名称。`load_slot`、`load_snapshot`、`load_multi` 分别用于乐器、快照和整个机架。`set_routing` 可给同一机架传多组 `routes`。确认目标并留好副本再试更改。更改 Kontakt 内部 MIDI 接收和输出时，默认保留 Cubase 轨道的通道设置。

面板读取为可选的 `read_panel=true`，依赖兼容的 Kontakt 8 Classic View、Windows PowerShell 和英文 OCR。追加时需显示 Instrument Navigator。系统脚本策略、窗口布局或缺少语言包可能使面板读取不可用。首次定位可传绝对路径或通过 `--sound-root` 加入本机库。按库给出的控制提示与实例实际发布值分别标明来源。未知库的 CC1 不预设用途。

[本轮验证记录](VALIDATION.md) · [按问题反馈](TESTING.md) · [工具清单](TOOLS.md)
