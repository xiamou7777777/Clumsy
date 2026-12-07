# Clumsy · 进程弱网版（Process Picker）

> 基于 [jagt/clumsy](https://github.com/jagt/clumsy) 0.3（上游提交 `d7c5fcfe`）的 Windows x64 增强版。
> 保留原版全部弱网能力，新增**进程选择器**：选中游戏进程后自动生成 WinDivert 过滤规则，
> 只影响目标进程的网络，不再拖慢整台电脑。

![Clumsy 主窗口](docs/screenshots/01-main.png)

## 这个版本解决什么问题

原版 Clumsy 按 IP、端口或协议过滤。测试游戏时通常要自己找服务器地址，规则难写，
稍不注意就会把浏览器、语音、下载等无关流量一起变慢。

本版在主窗口顶部增加了 **Choose process…**。选择器读取当前电脑上的进程，
按名称、EXE 或 PID 搜索；选中游戏真正联网的进程后，**Filtering** 会自动填入只读规则，
点 **Start** 即可只对这一个进程施加延迟、丢包、限速等效果。停止后点 **Manual filter**
可以回到原版的手工过滤与预设。

![原生进程选择器](docs/screenshots/02-picker.png)

## 功能

- **进程选择器**：Apps / Background processes 分组，显示图标、名称、EXE 和 PID；
  支持中文名、EXE 文件名和 PID 搜索，可刷新列表，按 PID 区分同名多开实例。
- **自动过滤规则**：根据目标 PID 的 TCP/UDP 端点生成 WinDivert 规则，只读显示在
  **Filtering** 中，不需要复制或手填。
- **跟踪重连**：运行中约每 500 ms 刷新一次端点，同一 PID 换端口或重连后规则自动跟随。
- **目标退出自动停止**：游戏进程结束时自动 Stop，避免规则悬空。
- **完整保留原版能力**：Lag、Drop、Throttle、Duplicate、Out of order、Tamper、
  Set TCP RST、Bandwidth，以及 Inbound/Outbound 方向、Presets、命令行参数。
- **随时回退**：点 **Manual filter** 恢复进入进程模式前的手工规则和预设。

## 快速开始

1. 下载并**完整解压**发行包（见下方“下载”），不要只拷 EXE，也不要直接在压缩包内运行。
   `clumsy.exe`、`WinDivert.dll`、`WinDivert64.sys`、`config.txt` 必须位于同一目录。
2. 启动游戏并进入能连接服务器的场景，关闭其他 Clumsy 实例。
3. 右键 `clumsy.exe` → **以管理员身份运行**（加载 WinDivert 驱动需要管理员权限）。
4. 点 **Choose process…**，搜索并选中真正联网的游戏进程，核对 **Executable** 和 **PID**。
5. 回到主窗口，只勾选一个效果，例如 **Lag** 填 `300` ms，或 **Drop** 填 `10`%，再点 **Start**。
6. 复测同一操作；点 **Stop** 恢复。重新启动游戏后需重新选择新 PID。

> 300 ms 是命中数据包每个方向的延迟参数，不是把游戏 Ping 固定为 300 ms；
> 10% 是命中包的随机丢弃概率，短时间实测比例会有波动。

## 下载

- 免安装发行包：[`release/clumsy-process-picker-x64.zip`](release/clumsy-process-picker-x64.zip)
- 图文 Word 手册：[`docs/Clumsy 进程弱网测试使用手册.docx`](docs/Clumsy%20进程弱网测试使用手册.docx)

发行包内容：`clumsy.exe`、`WinDivert.dll`、`WinDivert64.sys`、`config.txt`、
`PROCESS-MODE.zh-CN.md`、`LICENSE-Clumsy.txt`、`LICENSE-WinDivert.txt`。
首次运行由 WinDivert 加载其官方签名驱动，请确认 `WinDivert64.sys` 与 EXE 同目录。

## 文档

| 文档 | 内容 |
| --- | --- |
| [docs/USAGE.zh-CN.md](docs/USAGE.zh-CN.md) | 完整使用手册：选择进程、延迟/丢包示例、参数说明、排查方法 |
| [PROCESS-MODE.zh-CN.md](PROCESS-MODE.zh-CN.md) | 进程模式的匹配原理、隔离边界与限制 |
| [docs/BUILD.zh-CN.md](docs/BUILD.zh-CN.md) | 构建环境、编译、测试、截图与打包 |
| [CHANGELOG.md](CHANGELOG.md) | 相对上游 0.3 的改动记录 |
| [docs/Clumsy 进程弱网测试使用手册.docx](docs/Clumsy%20进程弱网测试使用手册.docx) | 带界面截图的 Word 手册，适合分发给测试同学 |

## 系统要求

- Windows 10 / 11 x64；Windows 7 / 8 未在本版验证。
- 需要管理员权限加载 WinDivert 驱动；受管控的电脑可能被安全策略拦截。
- 无需安装，不需要改游戏或装插件，也不需要配置系统代理。

## 隔离方式与边界

WinDivert 工作在数据包层，不能直接按 PID 匹配。本版从 Windows 连接表读取目标 PID 的端点：
TCP 使用协议、方向、双端 IP 和端口组成的完整五元组；UDP 只处理未被其他 PID 共用的本地端口。
无法确认归属的包直接放行。

因此这是**应用级弱网**，不是内核级绝对隔离：本机回环、共享端口、部分 IPv6/双栈链路、
广播/组播、代理或加速器代发的流量可能不受影响；目标进程未建立连接时，Filtering 会显示 `false`。
详见 [PROCESS-MODE.zh-CN.md](PROCESS-MODE.zh-CN.md)。

## 从源码构建

需要 x64 MinGW-w64 GCC（含 `windres`，支持 `-mcrtdll=msvcrt-os`）和 `mingw32-make`：

```powershell
mingw32-make -f Makefile.win64 test
mingw32-make -f Makefile.win64
```

输出到 `dist/clumsy-process-picker-x64/`，打包说明见 [docs/BUILD.zh-CN.md](docs/BUILD.zh-CN.md)。
仓库已包含 `external/` 下的 IUP 与 WinDivert 依赖，不需要额外下载。

## 目录结构

```text
src/                 主程序与进程选择/过滤模块
etc/                 资源、图标、清单、默认 config.txt
tests/               进程清单、过滤器、选择器、抓包测试
docs/                中文文档、Word 手册、界面截图与截图工具
external/            IUP 3.30 与 WinDivert 2.2.0 依赖
scripts/             本地回环 UDP 测试脚本
Makefile.win64       x64 MinGW 构建入口
```

## 与上游 0.3 的差异

| 项目 | 上游 0.3 | 本版 |
| --- | --- | --- |
| 过滤目标 | 手工填写 WinDivert 规则 | 额外支持选择进程并自动生成规则 |
| 进程列表 | 无 | Apps / Background 分组，支持搜索与刷新 |
| 规则刷新 | 无 | 运行中约每 500 ms 跟随目标端点 |
| 目标退出 | 不感知 | 自动停止并提示重新选择 |
| 原有功能 | Lag/Drop/… | 全部保留，Manual filter 可随时切回 |

## 测试

`mingw32-make -f Makefile.win64 test` 覆盖进程清单、Unicode 搜索、PID 身份校验、
选择器分组与图标、过滤器编译与匹配、UDP 套接字归属和进程退出处理。
测试不启动 WinDivert 驱动；实际游戏的端到端验收仍需在具备管理员权限的测试机上完成。

## 许可

本仓库沿用上游 [MIT License](LICENSE)。随包还包含 WinDivert（LGPLv3 / GPLv2 双许可）
和 IUP（MIT）等第三方组件，详见 [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md)。

## English

Clumsy makes Windows network conditions worse in a controlled way. This fork adds a native
**process picker**: choose the game's process, and Clumsy generates a read-only WinDivert filter
for that PID's TCP/UDP endpoints, so latency, loss, throttling and other effects apply only to the
selected application. It keeps every original 0.3 feature and can switch back via **Manual filter**.

Download the x64 package, extract it completely, run `clumsy.exe` as administrator, click
**Choose process…**, pick the game process, enable one effect and press **Start**.
See the Chinese documentation above for details and limitations.
