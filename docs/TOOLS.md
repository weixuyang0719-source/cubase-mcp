# 工具索引

普通 stdio 服务的三个配置共用同一套工具。表中标出该入口最早出现的配置，full 包含 core，maintenance 包含 full。core 为 49 个，full 为 81 个，maintenance 为 84 个。可选的 Codex 监听扩展单独注册。

无需安装即可查看 [full 模式的 81 份输入 Schema](tools.full.json)，这份快照来自独立环境里的真实 stdio 枚举。

需要精确字段时，在安装后运行 `python scripts/catalog.py --profile full --tool automation_edit`。换成 `--json tools.local.json` 可将完整 Schema 导出到新文件。命令只发起初始化和工具枚举，无需启动 Cubase。

“只读提示”来自 MCP 暴露的 readOnlyHint。它描述接口意图，不能代替权限边界。标记为“—”的工具可能包含多种动作，应检查具体 action。

## 工程与定位

| 工具 | 起始配置 | 只读提示 | 用途 |
| --- | --- | --- | --- |
|`cubase_status`|core|是|查看连接、桥版本、活动工程和在途回执|
|`cubase_launch`|core|—|启动 Cubase 或识别已启动的进程|
|`project_create`|core|—|从本机模板或空 Hub 创建工程并设置速度、初始轨道|
|`project_overview`|core|是|汇总工程、轨道、混音通道、选区和片段|
|`arrangement_read`|core|是|分页读取 MIDI 块及音频事件，区分事件自身静音和轨道状态|
|`project_history`|core|是|查看宿主撤销状态，或按请求号查询支持持久回执的动作|
|`project_save`|core|—|原位保存用 mode="save"，另存副本仍为默认模式，也可保留自动保存快照|
|`project_switch`|core|—|打开工程或切换到已打开的工程|
|`project_close`|full|—|关闭指定工程，明确选择如何处理未保存内容|
|`project_view_range`|full|—|设置显示区间和下方区可见性|
|`undo_edit`|core|—|请求撤回受支持的编辑|

## 走带与时间

| 工具 | 起始配置 | 只读提示 | 用途 |
| --- | --- | --- | --- |
|`transport_read`|core|是|读取播放状态、位置及循环信息|
|`transport_control`|core|—|控制播放、停止、定位和循环|
|`tempo_edit`|core|—|编辑速度|
|`time_signature_edit`|core|—|编辑拍号|
|`markers_edit`|core|—|管理标记|

## 轨道、文件夹与片段

| 工具 | 起始配置 | 只读提示 | 用途 |
| --- | --- | --- | --- |
|`tracks_create`|core|—|批量创建轨道|
|`track_rename`|core|—|重命名轨道|
|`project_select`|full|—|选择轨道或编排对象|
|`tracks_delete`|core|—|删除指定轨道|
|`tracks_group_to_folder`|core|—|新建文件夹并将指定轨道移入|
|`track_organize`|core|—|移动、着色、管理文件夹和自动化显示|
|`track_preset`|full|—|搜索、载入与复查多轨预设，跟踪创建任务|
|`part_create`|core|—|创建 MIDI 块|
|`part_edit`|core|—|修改 MIDI 块|
|`parts_batch_move`|full|—|批量移动块|
|`part_duplicate`|full|—|复制块及可选控制器事件|
|`parts_glue`|core|—|粘合 MIDI 块|
|`parts_delete`|core|—|删除指定 MIDI 块|
|`audio_event_read`|full|是|读取音频事件详情|
|`audio_event_edit`|core|—|编辑音频事件|
|`audio_events_delete`|full|—|按事件 ID 删除|

## 音符、表情与控制器

| 工具 | 起始配置 | 只读提示 | 用途 |
| --- | --- | --- | --- |
|`midi_read_notes`|core|是|读取块内或编辑器选区中的音符|
|`midi_add_notes`|core|—|批量写入音符|
|`midi_compose`|core|—|用音乐位置和音符描述批量写入|
|`midi_edit_notes`|core|—|逐音符修改音高、力度或时间|
|`midi_transform_notes`|core|—|对一组音符做变换|
|`note_expression_read`|full|是|读取单音表情|
|`note_expression_edit`|full|—|写入或编辑单音表情|
|`midi_delete_events`|core|—|删除 MIDI 事件|
|`midi_set_event_channels`|full|—|修改事件的 MIDI 通道|
|`midi_read_controls`|full|是|读取 CC|
|`midi_add_controls`|core|—|添加 CC|
|`midi_edit_controls`|full|—|修改 CC|
|`midi_read_lanes`|full|是|读取弯音、触后等事件|
|`midi_add_lane_points`|full|—|添加非 CC 控制事件|
|`midi_edit_lane_points`|full|—|逐事件修改非 CC 数据和位置|
|`expression_map`|full|—|查看与修改映射文件中的起音补偿、切换提前量，或打开设置窗口|
|`midi_file_io`|full|—|工程与 MIDI 文件之间的交换|
|`smf_file_exchange`|full|—|离线检查、拆分、合并标准 MIDI 文件|

## 混音、路由与自动化

| 工具 | 起始配置 | 只读提示 | 用途 |
| --- | --- | --- | --- |
|`mixer_read`|core|是|读取混音器通道状态|
|`mixer_meters_read`|core|是|采集电平及主输出响度数据|
|`mixer_edit`|core|—|改音量、声像、静音、独奏等，支持临时操作|
|`routing_read`|core|—|查看音频输入、输出或发送菜单|
|`routing_set`|core|—|设置音频路由|
|`mixer_send_edit`|full|—|调整发送|
|`midi_routing_read`|full|是|查询一条或多条 MIDI 轨的端口和通道|
|`midi_routing_set`|full|—|设置一条或多条 MIDI 轨的路由|
|`sidechain_read`|full|是|查看侧链|
|`sidechain_connect`|full|—|连接侧链|
|`channel_strip_read`|core|是|读取通道条|
|`channel_strip_edit`|full|—|编辑通道条|
|`automation_read`|core|是|读取通道或插件参数自动化曲线|
|`automation_edit`|core|—|新增、删除、逐点或批量编辑自动化|

## 插件与音色

| 工具 | 起始配置 | 只读提示 | 用途 |
| --- | --- | --- | --- |
|`plugins_search`|core|是|查找插件|
|`plugins_read_slots`|core|是|读取插槽和实例信息|
|`plugin_load`|core|—|加载乐器或效果器|
|`plugin_remove`|full|—|移除插件，可用 `expected_plugin_id` 指定预期实例|
|`plugin_slot_control`|core|—|控制插槽、顺序和预设|
|`plugin_parameters_read`|core|是|查询参数、原生显示与归一化值|
|`plugin_parameters_set`|core|—|指定参数单写或批写|
|`instrument_preset_load`|full|—|给乐器加载受支持的音色|
|`synth_patch`|full|—|[音色编辑](SYNTH.md)、文件对比、试听与实例应用|
|`kontakt_rack`|full|—|[Kontakt 8](UPGRADE-1.3.md) 槽位、快照、控制映射与 MIDI 路由|

## 采样、导入导出与批处理

| 工具 | 起始配置 | 只读提示 | 用途 |
| --- | --- | --- | --- |
|`media_search`|full|是|查找采样和音色|
|`mediabay_cache_search`|full|是|从 MediaBay 缓存检索|
|`media_preview`|full|—|试听媒体|
|`wav_export_verify`|core|是|检查 WAV 产物|
|`audio_import`|core|—|将素材导入工程|
|`audio_export_render`|core|—|按输出或多通道混缩、查询任务或就地渲染。见[示例](INTERACTION.md)|
|`cubase_batch`|core|—|组合支持批处理的调用|

## 维护界面

| 工具 | 起始配置 | 只读提示 | 用途 |
| --- | --- | --- | --- |
|`cubase_ui`|maintenance|—|管理窗口或执行显式界面操作|
|`cubase_window_capture`|maintenance|是|获取窗口截图|
|`cubase_command`|maintenance|—|执行支持的 Cubase 命令|
