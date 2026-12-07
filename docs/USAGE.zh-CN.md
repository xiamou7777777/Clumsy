# Clumsy 进程弱网版 · 完整使用手册

适用版本：Clumsy 0.3 · Process Picker（Windows x64）

本手册面向需要验证游戏在高延迟、丢包或重连场景下表现的测试人员。核心原则：
**先选真正联网的游戏进程，再一次只开一个弱网效果，最后用同一操作做基线、弱网、恢复三段对照。**

## 1. 准备

1. 完整解压发行包，确认以下文件在同一目录：

   ```text
   clumsy.exe
   WinDivert.dll
   WinDivert64.sys
   config.txt
   ```

   不要只拷贝 EXE，也不要从压缩包内直接运行。
2. 关闭其他正在运行的 Clumsy 实例。
3. 启动游戏并进入能与远端服务器交互的场景。
4. 右键 `clumsy.exe` → **以管理员身份运行**。加载驱动、抓包都依赖管理员权限。

![主窗口](screenshots/01-main.png)

主窗口顶部三个区域：

- **Choose process…**：打开进程选择器。
- 进程摘要（初始为 `Manual filter active`）：显示当前目标 EXE 与 PID。
- **Manual filter**：退出进程模式，恢复手工规则。

下方 **Filtering** 是实际生效的 WinDivert 规则。进程模式下只读，手工模式下可编辑。

## 2. 选择目标进程

点 **Choose process…** 打开选择器：

![进程选择器](screenshots/02-picker.png)

- **Apps**：当前桌面有可见顶层窗口的进程。
- **Background processes**：无可见窗口的进程。后台不等于没有网络，游戏辅助进程、
  反作弊、平台客户端常在这里。分组默认折叠，点标题旁的箭头展开。
- **Search**：支持应用名、EXE 文件名和 PID，不区分大小写，中文名称也可搜索；搜索会跨两组。
- **Refresh**：游戏刚启动或列表过期时刷新。
- 每行显示图标、名称、**Executable** 和 **PID**。列表面板底部汇总两组数量。

选中目标后点 **Select** 或双击。**Cancel** 保留原目标不变。

### 确认选对了进程

- 看 **Executable** 和 **PID**，不要只认图标或显示名。
- 不要选 Launcher / 启动器，除非你确定游戏流量由它转发。
- 同名多开、平台客户端和游戏主程序是不同 PID，不会自动合并。
- 可以用任务管理器「详细信息」按 PID 核对。

选择成功后：

- 顶部显示 `EXE (PID xxxx)`；
- **Filtering** 自动填入只读规则，无需复制；
- 状态栏显示命中规则数量，或提示当前没有符合条件的连接。

```text
PID 4820: 6 filter entries. Click Start and enable an effect below.
PID 4820: no eligible connections. Start to watch for connections.
```

`false` 表示暂时没有可匹配的连接，不一定是故障。先让游戏实际发起一次服务器交互再看。

## 3. 示例 A：给游戏加 300 ms 延迟

1. 在选择器搜索 `SilverPalace`，选择 **Executable** 为
   `SilverPalaceClient-Win64-Shipping.exe` 的运行实例，而不是 Launcher。
2. 回到主窗口，核对顶部 EXE、PID 与只读 **Filtering**。
3. 只勾选 **Lag**，保留 **Inbound** 和 **Outbound**，在 **Delay(ms)** 填 `300`。

   ![300 ms 延迟配置](screenshots/04-lag.png)

4. 记录基线后点 **Start**，重复同一个联机操作。
5. 同时让浏览器打开同一网页做对照：游戏应明显变慢，浏览器不应受影响。
6. 点 **Stop** 后再重复一次，确认恢复。

> 300 ms 是命中数据包在每个方向上的延迟参数，不是把游戏内 Ping 固定为 300 ms。

## 4. 示例 B：单独测试 10% 丢包

1. 先点 **Stop**。
2. 取消 **Lag**，只勾选下一行 **Drop**。
3. 保留 **Inbound** 和 **Outbound**，**Chance(%)** 填 `10`。
4. 点 **Start**，重复同一操作，观察是否出现重试、卡顿、回滚或断线。
5. 点 **Stop**，确认能否恢复。

10% 是命中包被随机丢弃的概率，短时间观察值通常不会正好是 10%。同一场景至少重复几轮。

## 5. 建议的记录方式

一次只开一个效果，保持场景和操作一致。推荐记录：

| 日期 | 目标 EXE / PID | 方向 | 参数 | 基线 | 弱网表现 | 恢复 |
| --- | --- | --- | --- | --- | --- | --- |
| 2026-01-01 | SilverPalaceClient-Win64-Shipping.exe / 4820 | 双向 | Lag 300 ms | 正常 | 响应变慢，浏览器无变化 | Stop 后恢复 |

示例数据为教学用途，不代表真实游戏测量结果。

## 6. 参数说明

| 功能 | 作用 | 关键参数 |
| --- | --- | --- |
| Lag | 延迟数据包 | Delay(ms) |
| Drop | 按概率丢包 | Chance(%) |
| Throttle | 限速排队 | Timeframe(ms)、Chance(%)、Drop Throttled |
| Duplicate | 复制数据包 | Count、Chance(%) |
| Out of order | 乱序发送 | Chance(%) |
| Tamper | 篡改数据 | Redo Checksum、Chance(%) |
| Set TCP RST | 发送 RST 断开连接 | RST next packet、Chance(%) |
| Bandwidth | 限制带宽 | Limit(KB/s) |

每项均可分别勾选 **Inbound**（入站）和 **Outbound**（出站）。
本机回环流量只能使用 outbound 过滤，这也是选择器会放行无法确认归属的数据包的原因之一。

**Presets** 下拉框提供原版预设，例如 `all sending packets`、`tcp ipv4 against specific ip`。
选择预设会填充 **Filtering**；进程模式下该框只读且由程序自动生成。

## 7. 手动模式与命令行

- **Manual filter**：停止状态下点击，恢复进入进程模式前的手工规则和预设。
- 手工模式仍可编辑 `config.txt` 增加自己的预设，格式为 `预设名:过滤规则`。
- 命令行参数格式为 `--键 值`，例如：

  ```bat
  clumsy.exe --filter "tcp.DstPort == 443" --lag on --lag-time 300
  ```

  一旦带参数启动，程序会按参数配置并自动开始过滤。键名与界面控件对应，
  如 `lag`、`lag-time`、`lag-inbound`、`drop`、`drop-chance`、`bandwidth` 等。
  命令行模式不会自动绑定进程，仍使用手工规则。

## 8. 常见问题

**列表里找不到游戏？**
游戏启动后点 **Refresh**；用 EXE 片段或 PID 搜索；无窗口进程在后台组；
受保护或不可访问的进程可能不显示。

**Filtering 一直是 `false`？**
如果状态提示没有符合条件的连接，先在游戏里进入联机并发起一次服务器交互。
若提示读取失败，重新选择正确进程；不要改用整机规则。

**重启游戏后没有效果？**
游戏退出会自动停止。用 **Choose process…** 重新选择新 PID；
同一 PID 内的端口变化会自动跟随。

**点 Start 出现驱动错误？**
确认管理员身份、`WinDivert.dll` / `WinDivert64.sys` 与 EXE 同目录、没有其他 Clumsy 实例。
记录状态栏提示和错误码，不要关闭 Windows 安全策略。

**其他应用也变慢了？**
先 **Stop**，确认没有选错进程（启动器、平台客户端、加速器），再检查是否仍处于
**Manual filter** 的宽泛规则。共享系统代理或加速器代发的流量可能无法按进程隔离。

**这些截图是真实游戏测试吗？**
截图由本版原生界面在测试夹具中渲染，进程、PID、地址和规则为教学示例，
没有用游戏或驱动执行截图中的网络测试。

## 9. 限制

- TCP 按协议、方向、双端 IP 与端口匹配；UDP 只处理未被其他 PID 共用的本地端口。
- 无法确认归属的包直接放行；延迟队列释放时也会复查归属。
- 默认跳过回环、IP 分片、部分双栈/IPv6 链路、UDP 多播/广播。
- 启动器、独立子进程、系统 DNS、共享端口、代理或加速器代发的流量不保证归入游戏 PID。
- 无合适规则时不会扩大捕获范围；这是应用弱网 QA 工具，不是整机带宽压测工具。
- 权限不足或系统策略不允许加载驱动时无法抓包，不要为运行本工具关闭系统安全设置。

更多原理见 [../PROCESS-MODE.zh-CN.md](../PROCESS-MODE.zh-CN.md)。
