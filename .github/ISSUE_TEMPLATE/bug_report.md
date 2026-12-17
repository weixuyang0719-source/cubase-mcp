---
name: Bug Report / 问题反馈
about: Report a bug, unexpected MCP tool output, or host interaction issue / 报告缺陷、工具回执异常或宿主交互问题
title: "[Bug] "
labels: bug
---

<!--
Public issue — please omit credentials, local paths, raw mailbox/SQLite logs, crash dumps, .cpr projects, commercial presets, and copyrighted audio.
Issues 公开可见，发帖前请删除账号密钥、本机绝对路径、原始日志、转储文件、工程文件、商业预设及音频。
English or Chinese is welcome. Skip fields that do not apply. / 中英文均可，无关项可留空。
-->

## Summary / 问题描述

A concise description of what you tried to do and what went wrong.
简要描述你想完成的操作以及实际发生的异常。

## Environment / 运行环境

- **Commit / Version**: (e.g. `main` @ `abc1234` or `v1.3.1`)
- **Native Bridge `build_id`**: (from `cubase_status` or `native/build/build.json`, or `offline`)
- **OS & Display**: Windows version, display language, UI scale
- **Cubase**: Exact `Cubase15.exe` file version (e.g. `15.0.30.287`) or `N/A (offline)`
- **Python & MCP Client**: Python version, client (Claude Desktop / Cursor / Codex / Claude Code / `scripts/client.py`), `--profile` (`core` / `full` / `maintenance`)

## Minimal Reproduction / 最小复现步骤

Include the smallest sequence of tool calls (with sanitized arguments) or the prompt used:

```json
// Example tool call(s)
```

## Expected vs. Actual Behavior / 预期与实际结果

- **Expected / 预期**:
- **Actual MCP Response / 实际回执** (include `request_id` if present):
- **Actual Cubase State / 宿主内实际状态** (or readback result):
- **Manual Intervention Needed / 是否需要手动接管**:

## Performance / UI Responsiveness (Optional / 可选)

If reporting latency or UI stalls, please separate:
- Project scale (track count, MIDI parts / audio events, playback state, foreground vs. background)
- Total tool elapsed time vs. longest UI freeze (mark estimates explicitly)
