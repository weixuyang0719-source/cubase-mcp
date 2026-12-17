# 安装、空工程验证与移除

如果只想研究接口，运行仓库根目录的离线例子即可。桥作为 DLL 运行在 Cubase 进程里，安装会改动系统级 Steinberg 共享组件目录，可能影响同一电脑的其他用户或宿主。请审查源码，只在有权限的测试机上使用本机可信构建。脚本不会下载文件、修改 Cubase 偏好、强关宿主或自动提权。

## 1. 普通账户准备

在仓库根目录用将来运行 Cubase 和 MCP 的普通账户执行。先按 [构建说明](README.md) 生成文件。请使用本地磁盘上的个人目录，避免允许其他用户写入通信文件。

```powershell
$box = Join-Path $env:LOCALAPPDATA 'Cubase MCP\cubase-internals'
New-Item -ItemType Directory -Path $box -Force | Out-Null
.\native\install.ps1 -Action Check
```

`Check` 只核对本机 Cubase 程序、构建清单、DLL 校验和与目标位置。若改过输出路径，给 Check、Install 同时传 `-BuildDir`。若 Cubase 不在默认位置，给两条命令传 `-CubaseExe` 对应的完整程序路径。校验和用于发现错版或传输变化，不构成发行者签名。

- `TargetFree = True` 表示没有同名 DLL 和安装凭据。记录本次输出的 Build 与 DllSha256。
- `AlreadyPresent = True` 或 `ReceiptPresent = True` 表示已有文件。脚本不会接管或覆盖。`OwnedAndUnchanged = True` 表示现有文件符合本脚本的上次安装凭据。此时 `InstalledBuild` 给出上次安装的版本，`InstalledBuildMatches` 比较两个构建标识，`InstalledBytesMatch` 另外比较两个 DLL 的实际摘要。重复编译可能产生相同构建标识和不同的 DLL 摘要。
- 若无匹配的共享目录、版本不符、构建缺失或身份不明，保留现场。不要用替换现有组件的办法测试。

从 1.3.0 或 1.2.0 升级前请分别保留旧版的本地构建目录与原有客户端配置。1.2.0 协作版原生标识为 `689a4d1f3a9c95d3`，1.3.0 协作版为 `186d9d44222d88f8`，1.3.1 协作版为 `580fc50bdfcf5aca`。确认旧版归本脚本管理后，按第 3 节移除再按第 2 节安装新版。回退时同样先移除本次安装，再使用旧版构建目录和配套客户端。安装脚本不切换 MCP 客户端。

## 2. 显式安装

保存并正常退出 Cubase 和 Nuendo。另开 64 位管理员 PowerShell，切到同一仓库根目录，检查输出与刚才一致后再执行安装。

```powershell
.\native\install.ps1 -Action Check
.\native\install.ps1 -Action Install
```

脚本只向 `%CommonProgramFiles%\Steinberg\Shared Components` 添加以下两个活动文件。

- `CodexMultiBridge.dll`
- `CodexMultiBridge.private-install.json`，记录所有权标识、构建 ID 和文件摘要

回到普通账户，启动 Cubase 并停留在 Hub。在仓库根目录执行连接检查。

```powershell
.\.venv\Scripts\python.exe scripts\connection.py --host
```

检查 `connected` 为 true、`build_id` 与 Check 相同、`pending_receipts` 为 0。无响应、出现恢复窗口、构建不符或票据未释放时，先暂停写入，不要重复提交。连接通过后再用[独立测试工程](../docs/TESTING.md)验证。若无法启动，正常退出宿主后移除本次安装，保留恢复选项、工程和诊断信息。

## 3. 移除

断开这条 MCP 配置并正常退出宿主。在管理员 PowerShell 中从仓库根目录运行下方命令。无需原构建目录，宿主版本更新后也可移除。

```powershell
.\native\install.ps1 -Action Uninstall
```

只有文件名、安装凭据和 DLL 摘要同时匹配时，脚本才会将两个文件改名为带相同随机后缀的 `.disabled` 文件。它们留在原目录，不会自动删除。脚本不处理其他组件、可选监听插件、用户通信历史、个人模板或项目。如果 DLL 已变化，或只有凭据没有对应文件，请先查清文件来源。
