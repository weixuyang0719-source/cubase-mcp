# 在本地构建 Cubase 15 原生桥

这份桥用于 Windows x64 的 Cubase Pro 15.0.30.287。它在宿主内运行，负责读取工程和执行由本地 MCP 请求的编辑。只在自己的测试环境使用，先用空白工程验证。进程版本、宿主内部布局或插件版本不匹配时可能出现拒绝、停顿或宿主异常。请保留版本和状态检查。

## 构建

使用安装了 Windows SDK 和 MSVC C++ 桌面开发组件的 **x64 Native Tools Command Prompt**。在仓库根目录用 Python 3.12 或更新版本运行，构建脚本只用标准库。

```bat
python native\build.py
```

如需自选输出目录，可用 `python native\build.py --out <directory>`。默认文件放在 `native/build/`。

| 文件 | 使用方式 |
| --- | --- |
| `CodexMultiBridge.dll` | 唯一需要交给宿主加载的本地构建产物。 |
| `multi_bridge.manifest.json` | 记录源文件集合、原生功能组件及生成文件的指纹。 |
| `build.json` | 记录当前 DLL 和 manifest 的完整 SHA-256、目标宿主 SHA-256 和 build_id。 |

生成与编译均在临时目录进行。构建过程不运行 Cubase，不加载桥，也不会安装任何文件。下一步见[安装和移除](INSTALL.md)。运行 Cubase 和 MCP 的账户应一致，双方使用 `%LOCALAPPDATA%\Cubase MCP\cubase-internals`。请勿把这个目录提交到 Git 或放入共享同步盘。

源码里保留了一些开发阶段的注释及生成模板。安装以本目录的说明为准，独立运行历史生成脚本可能在源码树中写入临时文件。

## 版本与校验

- 本机验证过的目标 `Cubase15.exe` 文件版本为 `15.0.30.287`，SHA-256 为 `8da1ef82ab0d005ca87568308212629eb55fa4a0ae01ef0aefc720eccf373763`。界面显示相同的 15.0.30 仍可能是另一份构建。遇到不同哈希请停止安装，保留校验，把版本与哈希反馈给维护者。
- 私测源码的原生 `build_id` 为 `2fc1a94e68ecb847`，维护环境 D94 候选的 ID 为 `d5db8292cb4333e3`。两者变更包括邮箱位置、完整性比较、原厂预设读取和生成依赖。以自己生成的 `build.json` 对照启动后的 `cubase_status`。源文件内容或行尾变化会引起原生标识变化，同源不同编译器生成的 DLL 哈希也可能不同。
- `src/host_fingerprint.inc` 验证宿主整体身份。`src/compat-pins.hpp` 用 1,788 条长度和 SHA-256 记录代替原有的二进制比对样本。内部标记只用于查找对应摘要。原有地址、对象身份、可读性检查和输入长度约束保留。普通数据之间的比较仍使用标准库。节拍列表底层诊断的 `expected_hex` 返回 null，改由 `expected_sha256` 表达预期摘要。
- 需要工厂 Pan One Shot 的 Note Expression 路径，会从本机 Cubase 安装目录读取 `Presets\Logical Edit\Note Expression\Create Pan One Shot.xml`，核验 XML 及其中单个载荷。若本机没有这个预设或内容不同，该项返回 `factory_pan_xml_missing_or_not_recognized`。本仓库未附预设。
- `src/prepare_multi_bridge.py` 组装宿主端代码。构建流程在生成前后执行原始内存、索引和栈界限检查，校验生成清单，编译后核对 x64、目标宿主摘要和构建标识，最后运行 `tests/checks.cpp` 和 `tests/audio_copy.cpp` 的离线检查。建议始终从 `native/build.py` 进入，以免在源码目录写入生成文件。

## 已验证的范围

本版已从干净的源目录离线编译，包含 888 个原生构建输入和 368 个组件。MSVC 报 312 个警告，构建完成。仓库中的检查程序验证摘要运算、目录完整性、普通比较以及邮箱路径。初版已对 1,788 个基准样本逐条做了本地内存核对，正反向比较通过，改动首位或缩短长度均被拒绝。基准样本不随仓库分发。

本版尚未在外部测试者的 Cubase 或维护者生产宿主中加载。以往制作环境的真机收据只适用于当时的 DLL。测试时请记录启动标识、首次读取时间、具体工具、请求结果和遇到的可见窗口。不要上传原始信箱、日志、第三方内容或用户工程。
