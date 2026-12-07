# Clumsy 0.3 · 进程弱网版（Windows x64）

基于 [Clumsy 官方 0.3](https://github.com/jagt/clumsy/tree/0.3)（`d7c5fcfe`）。保留原版的手工过滤、预设、命令行和弱网功能。此版本复用上游的 WinDivert 2.2.0 签名驱动，不需要修改游戏或给游戏装插件。

相关文档：[README](README.md) · [完整使用手册](docs/USAGE.zh-CN.md) · [构建与测试](docs/BUILD.zh-CN.md) · [变更记录](CHANGELOG.md)。
详细操作、界面截图及测试记录示例也可查阅随包《Clumsy 进程弱网测试使用手册》（Word）。截图使用本版原生界面和教学数据，不代表真实游戏抓包或测量结果。

## 怎么用

1. 如果下载的是压缩包，先解压整个目录。右键以管理员身份运行 `clumsy.exe`。`WinDivert.dll`、`WinDivert64.sys` 和 `config.txt` 应与 EXE 放在一起。运行前关闭其他 Clumsy 实例。
2. 启动游戏，点窗口顶部的 **Choose process…**。选择器显示 **Apps**（应用）和 **Background processes**（后台进程），每行有图标、名称、EXE 和 PID。直接在 **Search** 输入名称、EXE 或 PID 可以跨两组即时查找；进程刚启动时可点 **Refresh**。选中真正跑游戏的进程，点击 **Select** 或双击。**Filtering** 会自动显示只读规则，不需要复制或手填。
3. 先勾选 **Lag**（例如 300 ms）或 **Drop**（例如 10%），再点 **Start**。规则是 `false` 且状态提示没有符合条件的连接时，可以 Start 等待连接；若提示读取或驱动错误，按下文排查。运行中约每 500 ms 检查一次端点，规则会跟随同一个 PID 的重连或换端口。
4. **Stop** 停止弱网。退出游戏会自动停；重新启动游戏后请重新打开选择器并选择新 PID。要回到原版的自定义规则或预设，请在停止后点 **Manual filter**。

有应用时，后台组默认折叠；点击分组标题旁的箭头可以展开，搜索时会显示两组的匹配项。应用分组按当前桌面上可见的顶层应用窗口判断；无窗口的进程会在后台组，即使它属于游戏或前台应用。列表按 PID 区分进程，不会将启动器、主程序或同名辅助进程合并成一个弱网目标；图标取不到时显示 Windows 通用图标。

## 实操示例：延迟与丢包分开测

以 SilverPalace 为例，在选择器搜索 `SilverPalace`，按 **Executable** 和 **PID** 找到 `SilverPalaceClient-Win64-Shipping.exe` 的实际运行实例，不要选 Launcher；也可以用 `SilverPalaceClient` 缩小范围。游戏名称和 PID 以本机为准。选择后核对主窗口顶部的 EXE、PID 和只读 **Filtering**。

| 场景 | 设置 | 对照方法 |
| --- | --- | --- |
| 300 ms 延迟 | 只开 **Lag**，保留 **Inbound** 和 **Outbound**，**Delay(ms)** 填 `300` | 先记基线，点击 **Start** 后重复同一个联机操作，同时让浏览器打开同一网页做对照，再 **Stop** 复测。300 ms 是命中包每个方向的延迟参数，不是固定游戏 Ping。 |
| 10% 丢包 | 先 **Stop**，关 **Lag**，只开 **Drop**，保留两方向，**Chance(%)** 填 `10` | 重复同一操作，记录是否出现重试、卡顿或断线，以及停止后能否恢复。10% 是随机丢包概率，短时间实际比例会波动。 |

建议记录：目标 EXE/PID、游戏场景、方向、参数、基线 → 弱网 → 恢复，以及浏览器是否同时异常。若其他应用也受影响，先 **Stop**，确认没有选错进程或进入 **Manual filter**，再检查是否共用系统代理或加速器进程。

## 常见问题

- **列表里没有游戏**：游戏启动后点 **Refresh**，再用 EXE 片段或 PID 搜索；没有可见窗口时会列在后台组，受保护或不可访问的进程可能不显示。
- **规则一直是 `false`**：如果状态提示没有可匹配连接，远端联机并实际触发网络操作后重看；若底部提示读取失败，重新选择正确进程，不要改用宽泛的整机规则。
- **重启游戏后无效果**：游戏退出会自动停止；用 **Choose process…** 重新选择新 PID。仍在同一 PID 内的端口变化会自动检查。
- **点 Start 出现驱动错误**：确认管理员身份、DLL/SYS 同目录和无其他 Clumsy 实例。记录底部提示和错误码，不要关闭 Windows 安全策略。

## 隔离方式和边界

- WinDivert 的网络包层不能直接匹配 PID。程序从 Windows 连接表读取所选 PID 的端点，TCP 由协议、方向、两端 IP 和端口匹配；UDP 只处理没有其他 PID 共用的本地端口，有指定绑定地址时也匹配地址。不会用单独的服务器 IP 或端口取代完整 TCP 匹配。
- 候选包进入弱网模块前会复查当前归属；无法确认归属直接转发，不施加弱网。延迟队列释放时也会复查。无法生成安全规则时不扩大捕获范围。连接表和包层不共享 PID，因此不应将本功能视为内核级硬隔离；切换规则可能漏掉一小段流量。
- 默认跳过回环（包括同机客户端/服务器）、IP 分片、部分难以确定归属的双栈或 IPv6 链路本地流量，以及 UDP 多播/有限广播。启动器、独立子进程、系统 DNS、共享套接字、代理或加速器代发的流量，不保证能归入游戏 PID。此模式用于应用弱网 QA，不是整机带宽压测。
- 权限不足或系统策略不允许加载驱动时，程序无法开始抓包。不要为运行本版而关闭系统安全设置。

## 复现构建

在仓库根目录运行（需要带 `windres` 的 x64 MinGW-w64 GCC，支持 `-mcrtdll=msvcrt-os`，以及 `mingw32-make`）：

```powershell
mingw32-make -f Makefile.win64 test
mingw32-make -f Makefile.win64
```

输出到 `../dist/clumsy-process-picker-x64/`。测试覆盖进程清单、Unicode 搜索和 PID 身份校验，也会在隐藏的原生 Windows 对话框内检查分组、搜索、图标和选择。网络测试用 WinDivert 的用户态 DLL 验证规则的编译与匹配，用 Windows 原生套接字验证 UDP 归属，并在模拟驱动上验证刷新、未知归属转发和进程退出。不需要启动 WinDivert 驱动；实际游戏和驱动的端到端验收仍应在具备管理员权限的测试机上做。

若仅需更新 Word 手册文字，可使用 `python-docx` 和 `Pillow`，直接执行 `python -X utf8 docs/build_manual.py --require-all`。若也更新截图，在仓库根目录执行以下命令；截图测试只渲染独立测试桌面上的 Clumsy 界面，不启用网络模块或抓包：

```powershell
mingw32-make -f Makefile.win64 manual-captures
python -X utf8 docs/build_manual.py --require-all --from-bmp build/process-x64
```
